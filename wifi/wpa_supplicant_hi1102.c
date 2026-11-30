/* SPDX-License-Identifier: Apache-2.0 */

/* Build the AOSP capability probe with the same features as the supplicant. */
#define wpa_driver_nl80211_capa nl80211_read_hi1102_capabilities
#include "driver_nl80211_capa.c"
#undef wpa_driver_nl80211_capa

int wpa_driver_nl80211_capa(struct wpa_driver_nl80211_data *drv)
{
	int ret = nl80211_read_hi1102_capabilities(drv);

	/* HI1102 has already registered p2p0. Use that netdev for discovery. */
	if (ret == 0 && os_strcmp(drv->first_bss->ifname, "p2p0") == 0)
		drv->capa.flags &= ~WPA_DRIVER_FLAGS_DEDICATED_P2P_DEVICE;

	return ret;
}
