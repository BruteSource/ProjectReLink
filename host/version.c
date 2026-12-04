/* Which ReLink this is (nx2/version.py: the release and a fingerprint of the sources), for the log's first line, the
   control bridge, the Discord status and the crash record. nx2/build.py gives RELINK_VERSION to this file alone: the
   fingerprint changes with every source, and a new one then compiles this one small file, not hos_main.c. */
#ifndef RELINK_VERSION
#define RELINK_VERSION "unknown"
#endif

const char *hos_version(void) { return RELINK_VERSION; }
