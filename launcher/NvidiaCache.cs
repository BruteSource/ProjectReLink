using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;

namespace ReLink;

/// (relink) Room in NVIDIA's shader cache. NVIDIA's Windows driver keeps every program's shaders in one capacity, its global
/// profile's Shader Cache Size (1 GB unless changed), and the game's shaders overflow it: what it threw out is compiled again
/// at the next start. A build or a start raises it to 10 GB once, when the cache is on and under 4 GB, through NVIDIA's driver
/// settings (NVAPI's DRS calls in nvapi64.dll, the driver's own). Writing the global profile wants the administrator: the
/// launcher starts itself again with runas for that one setting, the first time only; a no leaves a note beside the launcher's
/// settings, so no later start asks again. RELINK_NVIDIA_CACHE=0 leaves it alone. No NVIDIA driver: nothing is done.
static class NvidiaCache
{
    public const uint TargetMb = 10240;
    const uint RoomMb = 4096;
    public const string ElevatedArg = "--nvidia-cache-elevated";
    public const string ReadArg = "--nvidia-cache-read";
    const string DeclinedNote = "nvidia_shader_cache_declined";
    const string Switch = "RELINK_NVIDIA_CACHE";

    public enum Outcome { Absent, Roomy, Raised, Declined, Failed }
    enum Refused { None, NeedsAdmin, Declined, Failed }

    /// The capacity in MB where the cache is on (null: off, or no answer)
    public static uint? EnabledCapacity(uint? enabled, uint? mb) => enabled is { } e && e != 0 ? mb : null;

    /// Whether a capacity is small enough to raise (0 is "unlimited" in the control panel, above 4 GB is left as chosen)
    public static bool NeedsRoom(uint mb) => mb >= 1 && mb < RoomMb;

    public static string NotePath(string folder) => Path.Combine(folder, DeclinedNote);

    // ------------------------------------------------------------------------------------------------- the decision
    /// The steps apart from NVAPI (a test gives its own): read, raise here, raise as the administrator when asking is allowed
    public static Outcome Raise(Func<(bool present, uint? mb)> capacity, Func<bool> raiseHere, Func<bool> needsAdmin,
                                Func<bool?> raiseElevated, bool ask)
    {
        var (present, mb) = capacity();
        if (!present) return Outcome.Absent;
        if (mb is not { } m || !NeedsRoom(m)) return Outcome.Roomy;
        if (raiseHere()) return Outcome.Raised;
        if (!needsAdmin()) return Outcome.Failed;
        if (!ask) return Outcome.Declined;
        return raiseElevated() switch { true => Outcome.Raised, false => Outcome.Declined, null => Outcome.Failed };
    }

    /// A build's or a start's check: the switch, the note of an earlier no, then Raise; the note kept or cleared by the outcome
    public static Outcome Auto(string folder, Func<string, string?> env,
                               Func<(bool present, uint? mb)> capacity, Func<bool> raiseHere, Func<bool> needsAdmin, Func<bool?> raiseElevated)
    {
        if (env(Switch) is { } v && (v.Trim() == "0" || v.Trim().Equals("off", StringComparison.OrdinalIgnoreCase))) return Outcome.Roomy;
        var note = NotePath(folder);
        var outcome = Raise(capacity, raiseHere, needsAdmin, raiseElevated, ask: !File.Exists(note));
        try
        {
            if (outcome == Outcome.Declined)
            {
                Directory.CreateDirectory(folder);
                File.WriteAllText(note, "the player declined the administrator prompt for NVIDIA's shader cache size\n");
            }
            else if (outcome is Outcome.Raised or Outcome.Roomy) File.Delete(note);
        }
        catch (Exception) { }
        return outcome;
    }

    /// The launcher's: NVIDIA's driver itself, the note beside launcher.ini
    public static Outcome AutoHere(string folder)
    {
        try
        {
            Refused last = Refused.None;
            return Auto(folder, Environment.GetEnvironmentVariable, Capacity,
                        () => { last = RaiseHere(); return last == Refused.None; }, () => last == Refused.NeedsAdmin, RaiseElevated);
        }
        catch (Exception) { return Outcome.Failed; }
    }

    // ------------------------------------------------------------------------------------------------- NVAPI
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern IntPtr LoadLibraryExW(string name, IntPtr file, uint flags);
    [DllImport("kernel32.dll")]
    static extern bool FreeLibrary(IntPtr module);
    [DllImport("kernel32.dll", CharSet = CharSet.Ansi)]
    static extern IntPtr GetProcAddress(IntPtr module, string name);
    const uint LOAD_LIBRARY_SEARCH_SYSTEM32 = 0x800;

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate IntPtr Query(uint id);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate int Init();
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate int Open(out IntPtr session);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate int SessionOp(IntPtr session);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate int Global(IntPtr session, out IntPtr profile);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate int Get(IntPtr session, IntPtr profile, uint id, [In, Out] uint[] setting);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate int Set(IntPtr session, IntPtr profile, [In, Out] uint[] setting);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl)] delegate int Name(uint id, [Out] char[] name);

    const uint CacheEnabled = 0x00198fff, CacheSize = 0x00ac8497;
    const int NoSetting = -160, NeedsAdminStatus = -137, Cancelled = 1223;
    // (NVDRS_SETTING, version 1: 12,320 bytes; its id at 4,100, its current value at 8,220)
    const int SettingWords = 12320 / 4, IdWord = 4100 / 4, CurrentWord = 8220 / 4;

    static uint[] NewSetting()
    {
        var s = new uint[SettingWords];
        s[0] = (1u << 16) | 12320u;
        return s;
    }

    sealed class Api : IDisposable
    {
        IntPtr module;
        public Init Unload = null!;
        public Open Open = null!;
        public SessionOp Destroy = null!, Load = null!, Save = null!;
        public Global Global = null!;
        public Get Get = null!;
        public Set Set = null!;
        public Name Name = null!;

        public static Api? Make()
        {
            var module = LoadLibraryExW("nvapi64.dll", IntPtr.Zero, LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (module == IntPtr.Zero) return null;
            var api = new Api { module = module };
            var q = GetProcAddress(module, "nvapi_QueryInterface");
            if (q == IntPtr.Zero) { api.Dispose(); return null; }
            var query = Marshal.GetDelegateForFunctionPointer<Query>(q);
            T? F<T>(uint id) where T : Delegate { var a = query(id); return a == IntPtr.Zero ? null : Marshal.GetDelegateForFunctionPointer<T>(a); }
            var init = F<Init>(0x0150e828);
            var unload = F<Init>(0xd22bdd7e);
            var open = F<Open>(0x0694d52e);
            var destroy = F<SessionOp>(0xdad9cff8);
            var load = F<SessionOp>(0x375dbd6b);
            var save = F<SessionOp>(0xfcbc7e14);
            var global = F<Global>(0x617bff9f);
            var get = F<Get>(0x73bf8338);
            var set = F<Set>(0x577dd202);
            var name = F<Name>(0xd61cbe6e);
            if (init == null || unload == null || open == null || destroy == null || load == null || save == null || global == null ||
                get == null || set == null || name == null || init() != 0)
            {
                FreeLibrary(module);
                api.module = IntPtr.Zero;
                return null;
            }
            (api.Unload, api.Open, api.Destroy, api.Load, api.Save, api.Global, api.Get, api.Set, api.Name) =
                (unload, open, destroy, load, save, global, get, set, name);
            return api;
        }

        public void Dispose()
        {
            if (module == IntPtr.Zero) return;
            try { Unload?.Invoke(); } catch (Exception) { }
            FreeLibrary(module);
            module = IntPtr.Zero;
        }
    }

    /// A DWORD setting of the global profile (the driver's default when the profile does not set it; null: unknown id)
    static uint? Dword(Api api, IntPtr session, IntPtr profile, uint id, uint fallback, out int status)
    {
        var s = NewSetting();
        status = api.Get(session, profile, id, s);
        if (status == NoSetting)
        {
            status = 0;
            return api.Name(id, new char[2048]) == 0 ? fallback : null;
        }
        return status == 0 ? s[CurrentWord] : null;
    }

    /// Runs op on the global profile in a loaded session; false when there is no NVIDIA driver; status is NVAPI's last
    static bool WithProfile(Func<Api, IntPtr, IntPtr, int> op, out int status)
    {
        status = 0;
        using var api = Api.Make();
        if (api == null) return false;
        if ((status = api.Open(out var session)) != 0) return true;
        try
        {
            if ((status = api.Load(session)) != 0) return true;
            if ((status = api.Global(session, out var profile)) != 0) return true;
            status = op(api, session, profile);
            return true;
        }
        finally { api.Destroy(session); }
    }

    static uint? CapacityIn(Api api, IntPtr session, IntPtr profile, out int status)
    {
        var enabled = Dword(api, session, profile, CacheEnabled, 1, out status);
        if (status != 0) return null;
        var mb = Dword(api, session, profile, CacheSize, 1024, out status);
        return status != 0 ? null : EnabledCapacity(enabled, mb);
    }

    /// Whether there is an NVIDIA driver, and the cache's capacity in MB where it is on
    public static (bool present, uint? mb) Capacity()
    {
        uint? mb = null;
        var present = WithProfile((api, session, profile) => { mb = CapacityIn(api, session, profile, out var st); return st; }, out _);
        return (present, mb);
    }

    static Refused RaiseHere()
    {
        var present = WithProfile((api, session, profile) =>
        {
            var mb = CapacityIn(api, session, profile, out var st);
            if (st != 0) return st;
            if (mb is not { } m || !NeedsRoom(m)) return 0;
            var s = NewSetting();
            s[IdWord] = CacheSize;
            s[CurrentWord] = TargetMb;
            if ((st = api.Set(session, profile, s)) != 0) return st;
            return api.Save(session);
        }, out var status);
        return !present || status == 0 ? Refused.None : status == NeedsAdminStatus ? Refused.NeedsAdmin : Refused.Failed;
    }

    /// The launcher again as the administrator for the one setting (true raised, false declined, null failed)
    static bool? RaiseElevated()
    {
        try
        {
            using var p = Process.Start(new ProcessStartInfo(Environment.ProcessPath!, ElevatedArg) { UseShellExecute = true, Verb = "runas" });
            if (p == null) return null;
            p.WaitForExit();
            return p.ExitCode == 0 ? true : null;
        }
        catch (System.ComponentModel.Win32Exception e) when (e.NativeErrorCode == Cancelled) { return false; }
        catch (Exception) { return null; }
    }

    /// ReLink.exe --nvidia-cache-elevated: the elevated helper's whole work (exit code 0 when it is roomy now)
    public static int ElevatedMain() => RaiseHere() == Refused.None ? 0 : 1;

    /// ReLink.exe --nvidia-cache-read <file>: what the driver says, written to the file (reads only; for a test or a report)
    public static int ReadMain(string file)
    {
        var (present, mb) = Capacity();
        File.WriteAllText(file, !present ? "nvidia_cache: no NVIDIA driver\n"
            : mb is { } m ? $"nvidia_cache: {m} MB{(NeedsRoom(m) ? $" (would be raised to {TargetMb})" : "")}\n" : "nvidia_cache: off or unknown\n");
        return 0;
    }
}
