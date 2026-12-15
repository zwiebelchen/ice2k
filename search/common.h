// common.h -- gemeinsame Hilfsfunktionen von i2ksearch (search.cpp,
// people.cpp)
#pragma once

#include <fx.h>
#include <FXPNGIcon.h>
#include <fxkeys.h>

#include <pwd.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <string>
#include <vector>

// Sprache nach LC_ALL / LC_MESSAGES / LANG (de* = Deutsch, sonst Englisch)
inline int detectGerman() {
	const char* v = getenv("LC_ALL");
	if (!v || !*v) v = getenv("LC_MESSAGES");
	if (!v || !*v) v = getenv("LANG");
	return v && strncmp(v, "de", 2) == 0;
}
inline const int german = detectGerman();
#define TR(en, de) (german ? (de) : (en))

#include <ice2k/comctl32.h>

inline std::string homeDir() {
	const char* h = getenv("HOME");
	if (h && *h) return h;
	struct passwd* pw = getpwuid(getuid());
	return pw ? pw->pw_dir : "/";
}

inline std::string shellQuote(const std::string& s) {
	std::string r = "'";
	for (char c : s) {
		if (c == '\'') r += "'\\''";
		else r += c;
	}
	return r + "'";
}

inline void runDetached(const std::string& cmd) {
	pid_t pid = fork();
	if (pid == 0) {
		setsid();
		pid_t p2 = fork();
		if (p2 == 0) {
			execl("/bin/sh", "sh", "-c", cmd.c_str(), (char*)NULL);
			_exit(127);
		}
		_exit(0);
	}
	if (pid > 0) waitpid(pid, NULL, 0);
}

inline std::string toLower(std::string s) {
	for (auto& c : s) c = (char)tolower((unsigned char)c);
	return s;
}

inline std::string trim(const std::string& s) {
	size_t a = s.find_first_not_of(" \t\r\n");
	if (a == std::string::npos) return "";
	size_t b = s.find_last_not_of(" \t\r\n");
	return s.substr(a, b - a + 1);
}

inline bool icontains(const std::string& hay, const std::string& needle) {
	if (needle.empty()) return true;
	return toLower(hay).find(toLower(needle)) != std::string::npos;
}

// Symbole (search.cpp)
extern FXApp* app;
extern FXIcon *icoSearch16, *icoSearch32, *icoFolder16, *icoDoc16, *icoExec16,
	*icoFolder32, *icoDoc32, *icoExec32, *icoBack, *icoForward, *icoUp, *icoMove,
	*icoCopy, *icoDelete, *icoViews, *icoFind, *icoHardDisk, *icoComputer,
	*icoPrinter, *icoPeople, *icoWeb, *icoMyDocs, *icoDesktop, *icoCdrom,
	*icoHistory, *icoUndo, *icoUser, *icoClose;

// Dialog "Personen suchen" (people.cpp)
FXMainWindow* openPeopleSearch(FXApp* a);
