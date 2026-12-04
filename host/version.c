/* Which ReLink this is (builder/crates/build-compile/src/generated/version.rs: the release and a fingerprint of the sources), for the log's first line, the
   control bridge, the Discord status and the crash record. builder/crates/build-compile gives RELINK_VERSION to this file alone: the
   fingerprint changes with every source, and a new one then compiles this one small file, not hos_main.c. */
#ifndef RELINK_VERSION
#define RELINK_VERSION "unknown"
#endif

const char *hos_version(void) { return RELINK_VERSION; }

/* The stamp of the builder that built this game (build_compile's build_stamp, the record's `stamp.builder`): the
   channel's hello says it, and the builder that starts the game refuses another's. "" when the build had none. */
#ifndef RELINK_BUILD_STAMP
#define RELINK_BUILD_STAMP ""
#endif

const char *hos_build_stamp(void) { return RELINK_BUILD_STAMP; }
