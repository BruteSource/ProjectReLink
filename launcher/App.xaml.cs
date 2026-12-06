namespace ReLink;

public partial class App : System.Windows.Application
{
    /// The chosen theme's colours (Theme.cs) before StartupUri makes the window: what it looks up is already theirs
    protected override void OnStartup(System.Windows.StartupEventArgs e)
    {
        // (relink) NVIDIA's shader cache size (NvidiaCache.cs): the elevated helper's one setting, or a reading, with no window
        if (e.Args.Length >= 1 && e.Args[0] == NvidiaCache.ElevatedArg) Environment.Exit(NvidiaCache.ElevatedMain());
        if (e.Args.Length >= 2 && e.Args[0] == NvidiaCache.ReadArg) Environment.Exit(NvidiaCache.ReadMain(e.Args[1]));
        Theme.Apply(Resources);
        base.OnStartup(e);
    }
}
