//#define onPaint onPaint2
//#define onPaint onPaint2
//#define drawBorderRectangle drawBorderRectangle2
#include <fx.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "branding.h"
#include "res/foxres.h"

#define _BANNER banner2k
#define _BANNERSHUT banner2k

static FXSettings settings;
static int loaded = 0;
const unsigned char* wbanner;

// gpt helped me for certain stuff here

static char buf[64];

static void loadSettings() {
  if (!loaded) {
    FXString path = FXSystem::getHomeDirectory() + "/.foxrc/Desktop";
    settings.parseFile(path, true);

    loaded = 1;
  }
}

// Which Windows to look like. Order: ICE2K_WINDOWS (for trying things out), the
// user's own choice in ~/.foxrc/Desktop, the system-wide switch shared with the
// administrative tools (/etc/ice2k/edition, "windows=srv03"), Windows 2000.
// Editions we have no artwork for yet fall back to the closest older one.
// Writable on purpose: desk.cpp changes the returned string in place.
static char version[16];

static int setVersion(const char* value) {
	char v[32];
	size_t n = 0;
	for (; value && *value && *value != '#' && n < sizeof(v) - 1; value++)
		if (!strchr(" \t\r\n\"", *value)) v[n++] = (*value >= 'A' && *value <= 'Z') ? *value + 32 : *value;
	v[n] = '\0';
	if (!strcmp(v, "2k") || !strcmp(v, "xp")) strcpy(version, v);
	else if (!strncmp(v, "srv", 3) && v[3] >= '0' && v[3] <= '9') strcpy(version, "srv03");
	else return 0;
	return 1;
}

static void pickVersion() {
	if (version[0] || setVersion(getenv("ICE2K_WINDOWS"))) return;
	loadSettings();
	if (setVersion(settings.readStringEntry("ICE2K", "windows", ""))) return;
	if (FILE* f = fopen("/etc/ice2k/edition", "r")) {
		char line[128];
		int found = 0;
		while (!found && fgets(line, sizeof(line), f)) {
			char* p = line + strspn(line, " \t");
			if (strncmp(p, "windows", 7)) continue;
			p += 7 + strspn(p + 7, " \t");
			if (*p == '=') found = setVersion(p + 1);
		}
		fclose(f);
		if (found) return;
	}
	setVersion("2k");
}

int i2kBGetWinVersionInt() {
	pickVersion();
	if (!strcmp(version, "xp")) return ICE2K_BRAND_WINXP;
	if (!strcmp(version, "srv03")) return ICE2K_BRAND_WINSRV03;
	return ICE2K_BRAND_WIN2K;
}

char *i2kBGetWinVersion() {
	pickVersion();
	return version;
}

// Professional or one of the servers. Order: ICE2K_EDITION (for trying things
// out), "edition=" of the logon screen (/etc/lightdm/ice2k-logon.conf, same
// names and same default "Server"), the administrative tools being installed,
// Professional.
static int parseEdition(const char* v) {
	if (strcasestr(v, "professional")) return ICE2K_EDITION_PROFESSIONAL;
	if (strcasestr(v, "datacenter")) return ICE2K_EDITION_DATACENTER;
	if (strcasestr(v, "advanced")) return ICE2K_EDITION_ADVANCED;
	return ICE2K_EDITION_SERVER;
}

int i2kBGetEditionInt() {
	static int edition = -1;
	if (edition >= 0) return edition;
	const char* env = getenv("ICE2K_EDITION");
	if (env && *env) return edition = parseEdition(env);
	if (FILE* f = fopen("/etc/lightdm/ice2k-logon.conf", "r")) {
		char line[256];
		edition = ICE2K_EDITION_SERVER;
		while (fgets(line, sizeof(line), f)) {
			char* p = line + strspn(line, " \t");
			if (strncmp(p, "edition", 7)) continue;
			p += 7 + strspn(p + 7, " \t");
			if (*p == '=') edition = parseEdition(p + 1);
		}
		fclose(f);
		return edition;
	}
	return edition = (!access("/usr/bin/srvcfg", X_OK) || !access("/usr/local/bin/srvcfg", X_OK))
	                 ? ICE2K_EDITION_SERVER : ICE2K_EDITION_PROFESSIONAL;
}

const unsigned char *i2kBGetWinBrandingImage(size_t *size) {
	loadSettings();
	int	windows = i2kBGetWinVersionInt();

	if (!wbanner) {	  
		if (windows == ICE2K_BRAND_WINXP) {
#ifdef __x86_64__
			wbanner = banner;
#else
			wbanner = bannerx86;
#endif
		} else if (windows == ICE2K_BRAND_WINSRV03) {
			wbanner = banner03;
		} else {
			wbanner = banner2k;
		}

		if (size != NULL) *size = sizeof(wbanner);
	}

	return wbanner;
}

const unsigned char *i2kBGetWinShutBrandingImage(size_t *size) {
	loadSettings();
	int windows = i2kBGetWinVersionInt();

	if (!wbanner) {
		if (windows == ICE2K_BRAND_WINXP) {
#ifdef __x86_64__
			wbanner = banner;
#else
			wbanner = bannerx86;
#endif
		} else if (windows == ICE2K_BRAND_WINSRV03) {
			wbanner = banner03;
		} else {
			switch (i2kBGetEditionInt()) {
				case ICE2K_EDITION_SERVER:     wbanner = banner2kservershut; break;
				case ICE2K_EDITION_ADVANCED:   wbanner = banner2kadvshut; break;
				case ICE2K_EDITION_DATACENTER: wbanner = banner2kdcshut; break;
				default:                       wbanner = banner2kshut;
			}
		}

		if (size != NULL) *size = sizeof(wbanner);
	}
	
	return wbanner;
}

int i2kBGetMicrosoftNameSafe(char* str, int len) {
	loadSettings();
	int windows = i2kBGetWinVersionInt();
	
	if (len > 2) {
		if (windows == ICE2K_BRAND_WINXP || windows == ICE2K_BRAND_WINSRV03) {
			strncpy(str, "Microsoft ®", len-1);
		} else {
			strncpy(str, "Microsoft (R)", len-1);
		}

		str[len-1] = '\0';
		return 1;
	}

	return 0;
}



char *i2kBGetMicrosoftName() {
	i2kBGetMicrosoftNameSafe(buf, sizeof(buf));
	return (char*)buf;
}

int i2kBGetCopyrightSymbolSafe(char* str, int len) {
	loadSettings();
	int windows = i2kBGetWinVersionInt();
	
	if (len > 2) {
		if (windows == ICE2K_BRAND_WINXP || windows == ICE2K_BRAND_WINSRV03) {
			strncpy(str, "©", len-1);
		} else {
			strncpy(str, "(C)", len-1);
		}

		str[len-1] = '\0';
		return 1;
	}

	return 0;
}


char *i2kBGetCopyrightSymbol() {
	i2kBGetCopyrightSymbolSafe(buf, sizeof(buf));
	return (char*)buf;
}

int i2kBGetFullOSNameSafe(char* str, int len) {
	loadSettings();
	int windows = i2kBGetWinVersionInt();
	
	if (len > 2) {
		if (windows == ICE2K_BRAND_WINXP) {
			strncpy(str, "Microsoft Windows XP", len-1);
		} else if (windows == ICE2K_BRAND_WINSRV03) {
			strncpy(str, "Microsoft Windows Server 2003", len-1);
		} else {
			strncpy(str, "Microsoft Windows 2000", len-1);
		}

		str[len-1] = '\0';
		return 1;
	}

	return 0;
}

char *i2kBGetFullOSName() {
	i2kBGetFullOSNameSafe(buf, sizeof(buf));
	return (char*)buf;
}


int i2kBGetOSNameSafe(char* str, int len) {
	loadSettings();
	int windows = i2kBGetWinVersionInt();
	
	if (len > 2) {
		if (windows == ICE2K_BRAND_WINXP) {
			strncpy(str, "Windows XP", len-1);
		} else if (windows == ICE2K_BRAND_WINSRV03) {
			strncpy(str, "Windows Server 2003", len-1);
		} else {
			strncpy(str, "Windows 2000", len-1);
		}

		str[len-1] = '\0';
		return 1;
	}

	return 0;
}

char *i2kBGetOSName() {
	i2kBGetOSNameSafe(buf, sizeof(buf));
	return (char*)buf;
}
