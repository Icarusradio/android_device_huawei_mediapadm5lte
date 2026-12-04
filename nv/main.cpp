// SPDX-License-Identifier: Apache-2.0
#include "migrate.h"

#include <android-base/file.h>
#include <android-base/hex.h>
#include <android-base/logging.h>
#include <android-base/properties.h>
#include <android-base/scopeguard.h>
#include <android-base/unique_fd.h>
#include <openssl/sha.h>

#include <fcntl.h>
#include <linux/magic.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <unistd.h>

#include <cerrno>
#include <charconv>
#include <cstdio>
#include <sstream>
#include <string>
#include <string_view>

namespace {

using android::base::unique_fd;
using Bytes = std::vector<uint8_t>;

constexpr char kDirectory[] = "/mnt/modem/mnvm2:0/modem_nv";
constexpr char kActive[] = "nv.bin";
constexpr char kStaging[] = ".nv.bin.cmr_spc008.tmp";
constexpr char kProfile[] = "/vendor/etc/radio/cmr_spc008.bin";
constexpr char kFirmware[] = "/vendor/modem/modem_fw/sec_balong_modem.bin";
constexpr char kS008Sha256[] = "2e018293e700811f610cc4142bbd33e103b38214a0b6db7e997245049c91ab25";
static_assert(sizeof(kS008Sha256) == SHA256_DIGEST_LENGTH * 2 + 1);

bool isNvPartition(int dir, struct stat* metadata) {
    struct stat partition {};
    struct statfs fs {};
    return fstat(dir, metadata) == 0 && fstatfs(dir, &fs) == 0 && fs.f_type == EXT4_SUPER_MAGIC &&
           stat("/dev/block/by-name/modemnvm_img", &partition) == 0 && S_ISBLK(partition.st_mode) &&
           metadata->st_dev == partition.st_rdev;
}

bool readNv(int fd, Bytes* bytes, struct stat* st) {
    if (fd < 0 || fstat(fd, st) != 0 || !S_ISREG(st->st_mode) || st->st_size <= 0 ||
        st->st_size > 8 * 1024 * 1024) {
        return false;
    }
    bytes->resize(st->st_size);
    return android::base::ReadFully(fd, bytes->data(), bytes->size());
}

bool isS008Firmware() {
    unique_fd fd(open(kFirmware, O_RDONLY | O_CLOEXEC | O_NOFOLLOW));
    if (fd < 0) return false;
    SHA256_CTX ctx;
    SHA256_Init(&ctx);
    uint8_t buffer[32768];
    ssize_t size;
    while ((size = TEMP_FAILURE_RETRY(read(fd.get(), buffer, sizeof(buffer)))) > 0) {
        SHA256_Update(&ctx, buffer, size);
    }
    if (size < 0) return false;
    uint8_t digest[SHA256_DIGEST_LENGTH];
    SHA256_Final(digest, &ctx);
    return android::base::HexString(digest, sizeof(digest)) == kS008Sha256;
}

bool readProductId(uint32_t* productId) {
    std::string cmdline;
    if (!android::base::ReadFileToString("/proc/cmdline", &cmdline)) return false;
    std::istringstream tokens(cmdline);
    std::string token;
    bool found = false;
    while (tokens >> token) {
        if (token.compare(0, 10, "productid=") != 0) continue;
        std::string_view value(token);
        value.remove_prefix(10);
        if (found || value.substr(0, 2) != "0x") return false;
        value.remove_prefix(2);
        auto result = std::from_chars(value.data(), value.data() + value.size(), *productId, 16);
        if (result.ec != std::errc{} || result.ptr != value.data() + value.size()) return false;
        found = true;
    }
    return found;
}

bool sameFile(const struct stat& a, const struct stat& b) {
    return a.st_dev == b.st_dev && a.st_ino == b.st_ino && a.st_size == b.st_size &&
           a.st_ctim.tv_sec == b.st_ctim.tv_sec && a.st_ctim.tv_nsec == b.st_ctim.tv_nsec;
}

bool replaceNv(int dir, const struct stat& original, const Bytes& target) {
    // The service runs before modem_sysboot_start. Only its private staging
    // name can be left over from an interrupted migration.
    struct stat stale {};
    if (fstatat(dir, kStaging, &stale, AT_SYMLINK_NOFOLLOW) == 0) {
        if (!S_ISREG(stale.st_mode) || stale.st_nlink != 1 || stale.st_dev != original.st_dev ||
            (stale.st_uid != 0 && stale.st_uid != original.st_uid) || unlinkat(dir, kStaging, 0) != 0) {
            return false;
        }
    } else if (errno != ENOENT) {
        return false;
    }

    unique_fd staged(openat(dir, kStaging, O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600));
    if (staged < 0) return false;
    auto cleanup = android::base::make_scope_guard([&] { unlinkat(dir, kStaging, 0); });
    if (!android::base::WriteFully(staged, target.data(), target.size()) ||
        fchown(staged.get(), original.st_uid, original.st_gid) != 0 ||
        fchmod(staged.get(), original.st_mode & 0777) != 0 || fsync(staged.get()) != 0 ||
        lseek(staged.get(), 0, SEEK_SET) != 0) {
        return false;
    }
    Bytes readback;
    struct stat st {};
    if (!readNv(staged.get(), &readback, &st) || readback != target ||
        fstatat(dir, kActive, &st, AT_SYMLINK_NOFOLLOW) != 0 || !sameFile(st, original) ||
        renameat(dir, kStaging, dir, kActive) != 0) {
        return false;
    }
    cleanup.Disable();
    return fsync(dir) == 0;
}

}  // namespace

int main(int, char** argv) {
    android::base::InitLogging(argv);
    if (android::base::GetProperty("ro.boot.product.hardware.sku", "") != "CMR-AL09") return 0;

    unique_fd dir(open(kDirectory, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC));
    struct stat directory {};
    if (dir < 0 || !isNvPartition(dir.get(), &directory)) {
        LOG(ERROR) << "Expected modemnvm_img mount is unavailable";
        return 1;
    }
    unique_fd active(openat(dir.get(), kActive, O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
    struct stat original {};
    Bytes source;
    if (!readNv(active.get(), &source, &original) || original.st_dev != directory.st_dev ||
        original.st_nlink != 1) {
        LOG(ERROR) << "Cannot read active NV from modemnvm_img";
        return 1;
    }
    switch (cmr::identifyNv(source)) {
        case cmr::NvStatus::Current:
            LOG(INFO) << "SPC008 already active";
            return 0;
        case cmr::NvStatus::Unsupported:
            return 0;
        case cmr::NvStatus::Invalid:
            LOG(ERROR) << "Invalid active NV layout or CRC";
            return 1;
        case cmr::NvStatus::Old:
            break;
    }
    if (!isS008Firmware()) {
        LOG(INFO) << "Keeping SPC006: expected S008 modem firmware not found";
        return 0;
    }
    uint32_t board;
    if (!readProductId(&board)) {
        LOG(ERROR) << "Missing or invalid modem productid";
        return 1;
    }

    unique_fd profile(open(kProfile, O_RDONLY | O_NOFOLLOW | O_CLOEXEC));
    struct stat profileStat {};
    Bytes defaults, target;
    if (!readNv(profile.get(), &defaults, &profileStat) || !cmr::migrateNv(source, defaults, board, &target)) {
        LOG(ERROR) << "Unsupported board or invalid SPC008 profile";
        return 1;
    }
    if (!replaceNv(dir.get(), original, target)) {
        PLOG(ERROR) << "Cannot publish and sync SPC008 active NV";
        return 1;
    }
    LOG(INFO) << "Migrated this device's active NV to SPC008";
    return 0;
}
