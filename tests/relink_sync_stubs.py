"""What ReLink's host/nn_os_sync.c adds in the functions the synchronisation tests cut out of it: the fast mutexes
(HOS_MUTEX_FAST, mxf_*: a mutex the game locks with no host object until a wait needs one) and the delay injection (HOS_DELAY,
inj_after_wait). Off here: those tests check the kernel objects' path, which is the one taken with the fast mutexes off.

add(text, names) puts the stubs of `names` (all of them by default) after the fixture's last #include line."""

STUBS = {
    "inj_after_wait": "static void inj_after_wait(void) {}   /* (HOS_DELAY: off) */",
    "mxf_use": "static int mxf_use(uint64_t m) { (void)m; return 0; }   /* (HOS_MUTEX_FAST: off here) */",
    "mxf_lock": "static int mxf_lock(uint64_t m) { (void)m; return 0; }",
    "mxf_unlock": "static int mxf_unlock(uint64_t m) { (void)m; return 0; }",
    "mxf_to_host": "static void mxf_to_host(uint64_t m, void *o) { (void)m; (void)o; }",
    "hos_vcore_checkpoint": "static void hos_vcore_checkpoint(void) {}",
}


def add(text, names=None):
    lines = ["/* (relink) tests/relink_sync_stubs.py: the fast mutexes and HOS_DELAY, off */"]
    first = len(text)
    for name in names or STUBS:
        if name + "(" in text and STUBS[name].split("{")[0] not in text:
            lines.append("__attribute__((unused)) " + STUBS[name])
            first = min(first, text.index(name + "("))
    if len(lines) == 1:
        return text
    # after the last #include before the first call, outside any #if: a fixture can have more #include lines further
    # down, and some in a branch the compiler does not take
    at, depth, pos = 0, 0, 0
    for line in text[:first].splitlines(keepends=True):
        pos += len(line)
        word = line.lstrip()
        if word.startswith("#if"):
            depth += 1
        elif word.startswith("#endif"):
            depth -= 1
        elif word.startswith("#include") and depth == 0:
            at = pos
    return text[:at] + "\n".join(lines) + "\n" + text[at:]
