#ifndef CONFIG_H
#define CONFIG_H

#define PROXY_HOST              "api.overheadtracker.com"
#define PROXY_PORT              443
#define WIFI_AP_NAME            "DELTA-SETUP"
#define NVS_NAMESPACE           "tracker"
#define WIFI_CONNECT_TIMEOUT_S  20
#define HOME_LAT_DEFAULT        -33.8614f
#define HOME_LON_DEFAULT        151.1397f
#define LOCATION_NAME           "RUSSELL LEA"
#define TZ_INFO                 "AEST-10AEDT,M10.1.0,M4.1.0/3"  /* Sydney, for the header clock */
#define WEATHER_REFRESH_MS      300000UL  /* 5 minutes */
#define SERVER_REFRESH_MS        10000UL  /* 10 seconds */
#define NEAREST_REFRESH_MS       10000UL  /* 10 seconds */
#define PORTAL_TIMEOUT_MS       300000UL  /* 5-minute captive portal timeout */
#define AUTO_CALL_HOLD_MS        20000UL  /* TFC auto page call hold time */
#define SRV_SLOW_MS               1500    /* avg proxy response above this = DEGRADED */
#define SRV_ERR_1H_MAX              30    /* errors in the last hour above this = DEGRADED */
#define MAX_AC_COUNT               100    /* max aircraft to scan in fetchNearest */
#define SOUND_PAGES                  0    /* 1 = CAB room sound + VIS visualizer pages and the mics */

#endif
