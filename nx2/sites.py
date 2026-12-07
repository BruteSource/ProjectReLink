"""(relink, T7) The game's hook sites (game/sites/sites.toml, game/mods/*/sites.toml) written into nx2's lifted C.

The sites are read, resolved and placed by the builder's own crate (builder/crates/sites: its reader, its signatures and
anchors, its checks), run over the image nx2 writes by its example placement_json (built beforehand, named by
RELINK_SITES_EXE: builder/crates/sites/examples/placement_json.rs): JSON, every placed site. This module checks each placed site again against
nx2's own functions, then records its hook for the emit, as the builder's edits crate turns it into code
(builder/crates/edits/src/site.rs and rules.rs), here as C:

  - entry: the hook first in the function's body, before anything of its own (its locals, a branch to its entry);
  - return, wrap: the function lifted as f_1<address>, under a wrapper f_<address> that calls it and then the hooks
    (return), or that calls the host's function with the body (wrap);
  - after, before, replace, branch, allow, jump: the emit's tables (Lifter.after, site_before, site_replace, site_branch,
    site_allow, site_jump: nx2/fastfp.py's "# (hooks)" lines), in every function the instruction is lifted in.

A function with a hook inside it keeps its registers in the context (Lifter.no_local): the hook reads and writes them
there. A function with a jump site keeps its flag stores (the jump's edge is one dead_flags does not see).

The flags (hos_site_on_<ident>, a byte), the slots (hos_site_fn_<ident>, an int (*)(Ctx *)), the rules' values and tables
and their readers' counts are the game's Rust's (game/crates/game-sites, its build.rs); the replaced call's callee is
nx2/rt/nx2_module.c's hos_site_callee."""
import json
import os
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)

DECL = "extern volatile uint8_t hos_site_on_%(i)s; extern int (*volatile hos_site_fn_%(i)s)(Ctx *A64_NOESC);"
GOTO = "{goto}"   # (site_branch's and site_jump's texts: where the emit puts the transfer to the target)
COND = "{cond}"   # (site_allow's texts: where the emit puts the branch's own test)
THEN = "{then}"   # (site_allow's texts: the branch's own block, its transfer to its target)
CALLEE = "hos_site_callee"   # (nx2/rt/nx2_module.c: the function a replaced bl calls, for its callback; per thread)

# The rules over a table (builder/crates/edits/src/rules.rs's templates): the game side's function, its arguments after
# the context and the table ("x:<name>" a register's whole value, "w:<name>" its low 32 bits, "0" a uint32_t 0), and the
# W argument its answer is written to (None: it answers nothing)
TABLE_RULES = {
    "life_rules_hit": ("hos_rules_life", ("x:target", "x:life", "w:old", "w:next", "w:hit"), "next"),
    "actor_writes": ("hos_actor_writes", ("x:actor",), None),
    "actor_binds": ("hos_actor_binds", ("x:actor",), None),
    "actor_hold": ("hos_actor_hold", ("x:actor",), None),
    "skeleton_pose": ("hos_actor_pose", ("x:skeleton",), None),
    "actor_animate": ("hos_actor_animate", ("x:actor",), None),
    "anim_advance": ("hos_anim_advance", ("x:controller",), None),
    "actor_lights": ("hos_actor_lights", ("x:slot", "w:state"), "state"),
    "spawn_rules_max": ("hos_rules_spawn_max", ("x:target", "x:cell", "w:value"), "value"),
    "spawn_rules_life": ("hos_rules_spawn_life", ("x:target", "x:cell", "w:value"), "value"),
    "query_answer": ("hos_query_answer", ("x:node", "w:answer"), "answer"),
    "reward_rules_drop": ("hos_rewards_drop", ("x:drop", "x:info"), None),
    "reward_rules_gift": ("hos_rewards_gift", ("x:frame", "x:node"), None),
    "reward_rules_count": ("hos_rewards_gift_count", ("x:frame", "w:count"), "count"),
    "price_rules": ("hos_rules_price", ("x:node", "x:shop", "x:at", "w:price"), "price"),
    "scale_rules": ("hos_rules_scale", ("0", "w:value"), "value"),
    "scale_rules_by": ("hos_rules_scale", ("w:key", "w:value"), "value"),
    "bottle_rules": ("hos_rules_bottle", ("w:content",), "content"),
}
RULE_FORMS = ("entry", "return", "after", "before")
NEEDS = {"after": (("op",), "a plain instruction"), "replace": (("op", "bl", "blr"), "a plain instruction or a call"),
         "branch": (("bcond", "cbz", "tbz"), "a conditional branch"),
         "allow": (("bcond", "cbz", "tbz"), "a conditional branch")}


class SitesError(SystemExit):
    pass


def enabled():
    """RELINK_SITES=0 leaves the sites out (a lift for a comparison): the game's features that are sites do nothing then"""
    return os.environ.get("RELINK_SITES", "1").strip() != "0"


def prebuilt_exe():
    """(relink) the release's own placement_json, beside the tools (tools/prebuilt, built by the Windows workflow with the game's
    Rust): a player's PC has no cargo. None in a checkout without it"""
    p = os.path.join(ROOT, "prebuilt", "placement_json.exe" if os.name == "nt" else "placement_json")
    return p if os.path.isfile(p) else None


def tool_command(img_dir, out):
    """the placement's command: RELINK_SITES_EXE, the built placement_json (built with the game's Rust, as cargo builds it
    there: its registry, target and linker; a cargo run from here would take cargo's defaults, and may fetch crates)"""
    args = ["--image", img_dir, "--tables", os.path.join(ROOT, "game"), "--out", out]
    exe = os.environ.get("RELINK_SITES_EXE", "").strip() or prebuilt_exe() or ""
    if not exe or not os.path.isfile(exe):
        raise SitesError("hooks: RELINK_SITES_EXE is %s: the sites are placed by builder/crates/sites's example "
                         "placement_json (cargo build --release -p sites --example placement_json, with the game's Rust "
                         "toolchain), named by RELINK_SITES_EXE; RELINK_SITES=0 lifts without the sites"
                         % ("%r, not a file" % exe if exe else "unset"))
    return [exe] + args


def start(img_dir, out):
    """the placement started over the image just written (it runs while nx2 discovers its functions): wait() reads it"""
    if os.path.exists(out):
        os.remove(out)
    log = open(out + ".log", "w")
    return subprocess.Popen(tool_command(img_dir, out), stdout=log, stderr=subprocess.STDOUT), out, log, time.time()


def wait(job):
    p, out, log, t0 = job
    code = p.wait()
    log.close()
    text = open(out + ".log", errors="replace").read()
    if code != 0 or not os.path.exists(out):
        raise SitesError("hooks: the placement (builder/crates/sites, placement_json) failed (exit %s):\n%s"
                         % (code, text[-6000:]))
    print("hooks: placement by builder/crates/sites in %.0fs" % (time.time() - t0), flush=True)
    return json.load(open(out))


def decl(i):
    return DECL % {"i": i}


def reg(s, name, cls):
    for a in s["args"]:
        if a.get("name") == name and a["class"] == cls:
            return a["reg"]
    raise SitesError("hooks: %s: the rule's argument %s (%s) is not among its args" % (s["name"], name, cls))


def rule_text(s):
    """a rule's C, straight-line (builder/crates/edits/src/site.rs rule() and rules.rs code())"""
    h = s["hook"]
    rule, sym, name = h["rule"], h["symbol"], s["name"]
    note = "   /* (nx2/sites.py: rule %s) */" % name
    if rule in ("mul_f32", "scale_f32"):
        out = reg(s, "out", "s")
        src = reg(s, "in", "s") if rule == "mul_f32" else out
        on = "_k" if rule == "mul_f32" else "_k && _k != 0x3f800000u"
        return ("    { extern volatile uint32_t %s; const uint32_t _k = %s; if (%s) { float _x, _m; uint32_t _w; "
                "memcpy(&_x,&c->vreg[%d][0],4); memcpy(&_m,&_k,4); _x *= _m; memcpy(&_w,&_x,4); c->vreg[%d][0] = _w; "
                "c->vreg[%d][1] = 0; } }%s" % (sym, sym, on, src, out, out, note))
    if rule == "note_u64":
        return "    { extern volatile uint64_t %s; %s = c->x[%d]; }%s" % (sym, sym, reg(s, "what", "x"), note)
    if rule not in TABLE_RULES:
        raise SitesError("hooks: %s: rule %s has no C template in nx2/sites.py" % (name, rule))
    fn, params, answer = TABLE_RULES[rule]
    readers = h["readers"]
    types, call = [], []
    for p in params:
        if p == "0":
            types.append("uint32_t")
            call.append("0u")
            continue
        cls, arg = p.split(":")
        n = reg(s, arg, cls)
        types.append("uint64_t" if cls == "x" else "uint32_t")
        call.append("c->x[%d]" % n if cls == "x" else "(uint32_t)c->x[%d]" % n)
    gate = "__atomic_load_n(&%s, __ATOMIC_RELAXED)" % sym
    if rule == "life_rules_hit":   # (the write must lower the life first: most writes are unchanged lives)
        gate = "(uint32_t)c->x[%d] < (uint32_t)c->x[%d] && %s" % (reg(s, "next", "w"), reg(s, "old", "w"), gate)
    ret = "uint32_t" if answer else "void"
    if answer:
        n = reg(s, answer, "w")
        work = "c->x[%d] = _t ? (uint64_t)%s(c, _t, %s) : c->x[%d];" % (n, fn, ", ".join(call), n)
    else:
        work = "%s(c, _t, %s);" % (fn, ", ".join(call))
    return ("    { extern const void *volatile %(sym)s; extern volatile uint32_t %(rd)s; "
            "extern %(ret)s %(fn)s(Ctx *, const void *, %(types)s); "
            "if (%(gate)s) { __atomic_add_fetch(&%(rd)s, 1, __ATOMIC_SEQ_CST); "
            "const void *_t = __atomic_load_n(&%(sym)s, __ATOMIC_SEQ_CST); %(work)s "
            "__atomic_sub_fetch(&%(rd)s, 1, __ATOMIC_RELEASE); } }%(note)s"
            % dict(sym=sym, rd=readers, ret=ret, fn=fn, types=", ".join(types), gate=gate, work=work, note=note))


def callback_text(s, form, can_return=False):
    """a callback site's C at its point (builder/crates/edits/src/site.rs code()): its flag byte tested, its slot called
    with the context, as its form asks"""
    i = s["ident"]
    d = decl(i)
    note = "   /* (nx2/sites.py: site %s) */" % s["name"]
    if form in ("branch", "jump"):
        return "    { %s if (hos_site_on_%s && hos_site_fn_%s(c)) { %s } }%s" % (d, i, i, GOTO, note)
    if form == "allow":   # (taken when its own test holds and then: the flag off, or the answer not 0)
        return "{ %s if (%s && (!hos_site_on_%s || hos_site_fn_%s(c))) %s }%s" % (d, COND, i, i, THEN, note)
    if form == "entry" and can_return:
        return "    { %s if (hos_site_on_%s && hos_site_fn_%s(c)) return; }%s" % (d, i, i, note)
    return "    { %s if (hos_site_on_%s) hos_site_fn_%s(c); }%s" % (d, i, i, note)


def replace_text(s, pc, kind, callee):
    """`if (on) { [x30 = the return address; hos_site_callee = callee;] fn(c); } else { the instruction }`: the emit
    closes the else after the instruction's own C (REPLACE_END)"""
    i = s["ident"]
    pre = ""
    extra = ""
    if kind in ("bl", "blr"):
        pre += "c->x[30] = 0x%xULL; " % (pc + 4)
    if callee is not None:
        extra = "extern _Thread_local uint64_t %s; " % CALLEE
        pre += "%s = 0x%xULL; " % (CALLEE, callee)
    return "    { %s%s if (hos_site_on_%s) { %shos_site_fn_%s(c); } else {   /* (nx2/sites.py: site %s) */" % (
        extra, decl(i), i, pre, i, s["name"])


def _add(table, key, text):
    table[key] = (table[key] + "\n" if key in table else "") + text


def _table(lifter, name):
    t = getattr(lifter, name, None)
    if t is None:
        t = {}
        setattr(lifter, name, t)
    return t


def apply(lifter, doc, log=print):
    """the placed sites (wait()'s JSON) checked against nx2's functions and recorded for the emit. Returns how many.
    SitesError naming each site that does not fit"""
    bad, lines = [], []
    funcs = lifter.funcs
    pc_holders = {}

    def holders(pc):
        if pc not in pc_holders:
            pc_holders[pc] = sorted(e for e, (b, _) in funcs.items() if pc in b)
        return pc_holders[pc]

    keep_flags = set()
    wrapped = _table(lifter, "site_wrap")
    differ = 0
    for s in doc["sites"]:
        name, entry, point, hook = s["name"], s["entry"], s["point"], s["hook"]
        form = point["form"]
        fname = "f_%08x" % entry
        if entry not in funcs:
            bad.append("  %s: %s is not a function nx2 found" % (name, fname))
            continue
        if entry in lifter.plt:
            bad.append("  %s: %s is a PLT stub: its code is not lifted" % (name, fname))
            continue
        if hook["kind"] == "wrapper":
            if form != "wrap":
                bad.append("  %s: a wrapper at %s" % (name, form))
                continue
            if entry in wrapped or entry in _table(lifter, "site_return"):
                bad.append("  %s: %s runs under a wrapper already" % (name, fname))
                continue
            wrapped[entry] = hook["host"]
            lines.append("hooks: %s at %s's wrap (%s)" % (name, fname, hook["host"]))
            continue
        if hook["kind"] == "rule":
            if form not in RULE_FORMS:
                bad.append("  %s: a rule at %s" % (name, form))
                continue
            text = rule_text(s)
        else:
            text = callback_text(s, form, point.get("can_return", False))
        if form in ("entry", "return"):
            if form == "return" and entry in wrapped:
                bad.append("  %s: a return site on %s, which the host wraps" % (name, fname))
                continue
            _add(_table(lifter, "site_entry" if form == "entry" else "site_return"), entry, text)
            lines.append("hooks: %s at %s's %s%s" % (name, fname, form, " (rule %s)" % hook["rule"]
                                                      if hook["kind"] == "rule" else ""))
            continue
        pc = point["pc"]
        body = funcs[entry][0]
        if pc not in body:
            bad.append("  %s: %s+%#x is not an instruction nx2 lifts in the function" % (name, fname, pc - entry))
            continue
        kind = body[pc][0][0]
        if form in NEEDS and kind not in NEEDS[form][0]:
            bad.append("  %s: %s+%#x is a %s in nx2's lift, not %s" % (name, fname, pc - entry, kind, NEEDS[form][1]))
            continue
        hs = holders(pc)
        if sorted(s["holders"]) != hs:
            differ += 1
            lines.append("hooks: %s: nx2 lifts %s+%#x in %s (the builder's discovery: %s): hooked in nx2's" % (
                name, fname, pc - entry, ", ".join("f_%08x" % h for h in hs),
                ", ".join("f_%08x" % h for h in s["holders"])))
        plt_holders = [h for h in hs if h in lifter.plt]
        if plt_holders:
            bad.append("  %s: %s+%#x is in a PLT stub f_%08x" % (name, fname, pc - entry, plt_holders[0]))
            continue
        if form == "jump":
            target = point["to"]
            lost = [h for h in hs if target not in funcs[h][0]]
            if lost:
                bad.append("  %s: %s+%#x is lifted in f_%08x too, which does not have %#x, where it jumps" % (
                    name, fname, pc - entry, lost[0], target))
                continue
            tail = [h for h in hs if target != h and target in lifter.entries]
            if tail:
                bad.append("  %s: %#x, where it jumps, is a function's entry: a tail call in f_%08x" % (name, target, tail[0]))
                continue
            jumps = _table(lifter, "site_jump")
            if pc in jumps:
                bad.append("  %s: %s+%#x has a jump site already" % (name, fname, pc - entry))
                continue
            jumps[pc] = (target, text)
            for h in hs:
                funcs[h][1].add(target)
            keep_flags.update(hs)
        elif form == "after":
            if pc in _table(lifter, "site_replace"):
                bad.append("  %s: %s+%#x is replaced by another site: one or the other" % (name, fname, pc - entry))
                continue
            _add(lifter.after, pc, text)
        elif form == "before":
            _add(_table(lifter, "site_before"), pc, text)
        elif form in ("branch", "allow"):
            mine = _table(lifter, "site_" + form)
            theirs = _table(lifter, "site_" + ("allow" if form == "branch" else "branch"))
            if pc in mine or pc in theirs:
                bad.append("  %s: %s+%#x has a branch or an allow site already" % (name, fname, pc - entry))
                continue
            mine[pc] = text
        elif form == "replace":
            replaced = _table(lifter, "site_replace")
            if pc in replaced or pc in lifter.after:
                bad.append("  %s: %s+%#x is replaced by another site, or has C after it: one or the other" % (
                    name, fname, pc - entry))
                continue
            callee = None
            if kind == "bl":
                callee = lifter.callee(body[pc][0][1])
                if callee not in lifter.entries or callee in (getattr(lifter, "setjmp_owner", None) or {}):
                    bad.append("  %s: %s+%#x calls %#x, not a function the lift calls plainly" % (
                        name, fname, pc - entry, callee))
                    continue
                if point.get("callee") is not None and point["callee"] != callee:
                    bad.append("  %s: %s+%#x: nx2 calls %#x there, the builder %#x" % (
                        name, fname, pc - entry, callee, point["callee"]))
                    continue
            replaced[pc] = replace_text(s, pc, kind, callee)
        else:
            bad.append("  %s: form %s unknown to nx2/sites.py" % (name, form))
            continue
        lifter.no_local.update(hs)   # (the hook reads and writes the registers in the context)
        lines.append("hooks: %s %s %s+%#x%s%s" % (
            name, form, fname, pc - entry, " (rule %s)" % hook["rule"] if hook["kind"] == "rule" else "",
            " (in %d functions)" % len(hs) if len(hs) > 1 else ""))
    # (a replaced instruction has no C after it)
    both = sorted(set(_table(lifter, "site_replace")) & set(lifter.after))
    if both:
        bad.append("  %#x is replaced and has C after it" % both[0])
    if bad:
        raise SitesError("hooks: %d site(s) do not fit nx2's lift:\n%s" % (len(bad), "\n".join(bad)))
    lifter.site_keep_flags = keep_flags
    for x in lines:
        log(x)
    log("hooks: %d site(s) written into nx2's lift (%d whose code nx2 lifts in other functions than the builder)" % (
        len(lines), differ))
    return len(lines)


def head_of(e):
    return "void f_%08x(Ctx *__restrict A64_NOESC c) {\n" % e


def inner_name(e):
    """the name a wrapped function is lifted under: f_1<address>, 9 hex digits (no guest function has that name;
    builder/crates/edits Wrap::body_symbol)"""
    assert e < 1 << 32, "a wrapped function's entry %#x is past 32 bits" % e
    return "f_1%08x" % e


def splice_entry(text, e, hook):
    head = head_of(e)
    at = text.index(head) + len(head)
    return text[:at] + hook + "\n" + text[at:]


def wrap(text, e, inside):
    """text with f_<e> lifted as inner_name(e), after a wrapper f_<e> whose body is `inside`: every way out of the body (a
    ret, a tail call, an indirect jump) comes back to the wrapper. The wrapper first, so a name's comment stays before it"""
    head = head_of(e)
    at = text.index(head)
    return text[:at] + head + inside + "\n}\n" + head.replace("f_%08x(" % e, inner_name(e) + "(", 1) + text[at + len(head):]


_installed = False


def install():
    """wrap the lifter's emit: the entry's hooks first in the body; a function with return sites, or a host's wrapper, is
    lifted as f_1<address> under a wrapper f_<address>. Once, at nx2/lift.py's module level, so the emit's new processes
    wrap it the same way (their tables: nx2/chunks.py EMIT_TABLES). A function with none is written as before"""
    global _installed
    if _installed:
        return
    _installed = True
    import a64_lift
    base_emit_function = a64_lift.Lifter.emit_function

    def emit_function(self, e, texts):
        text, refs = base_emit_function(self, e, texts)
        hook = (getattr(self, "site_entry", None) or {}).get(e)
        if hook is not None:
            text = splice_entry(text, e, hook)
        inner = inner_name(e) if e < 1 << 32 else None
        hook = (getattr(self, "site_return", None) or {}).get(e)
        if hook is not None:
            text = wrap(text, e, "    { extern void %s(Ctx *A64_NOESC); %s(c); }\n%s" % (inner, inner, hook))
        host = (getattr(self, "site_wrap", None) or {}).get(e)
        if host is not None:
            text = wrap(text, e, "    { extern void %s(Ctx *A64_NOESC); extern void %s(Ctx *, void (*)(Ctx *)); "
                                 "%s(c, %s); }   /* (nx2/sites.py: wrap) */" % (inner, host, host, inner))
        return text, refs

    a64_lift.Lifter.emit_function = emit_function
