using Xunit;

namespace ReLink.Tests;

/// (relink) NvidiaCache.cs's decision, apart from NVIDIA's driver: what is raised, when the administrator is asked, the note
public class NvidiaCacheTests
{
    sealed class Fake
    {
        public bool Present = true, AdminHere, Accepts;
        public uint? Mb;
        public int Asked, Raises;
        public (bool, uint?) Capacity() => (Present, Mb);
        public bool RaiseHere() { if (!AdminHere) return false; Raises++; Mb = NvidiaCache.TargetMb; return true; }
        public bool NeedsAdmin() => !AdminHere;
        public bool? RaiseElevated() { Asked++; if (!Accepts) return false; Mb = NvidiaCache.TargetMb; return true; }
    }

    static string Folder()
    {
        var d = Path.Combine(Path.GetTempPath(), "relink-nvcache-" + Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(d);
        return d;
    }

    static NvidiaCache.Outcome Auto(Fake f, string folder, string? sw = null) =>
        NvidiaCache.Auto(folder, k => k == "RELINK_NVIDIA_CACHE" ? sw : null, f.Capacity, f.RaiseHere, f.NeedsAdmin, f.RaiseElevated);

    [Theory]
    [InlineData(0u, 1024u, null)]          // (the cache off)
    [InlineData(1u, 1024u, 1024u)]
    public void The_capacity_counts_only_where_the_cache_is_on(uint enabled, uint mb, uint? want) =>
        Assert.Equal(want, NvidiaCache.EnabledCapacity(enabled, mb));

    [Theory]
    [InlineData(0u, false)]      // (unlimited)
    [InlineData(1u, true)]
    [InlineData(1024u, true)]
    [InlineData(4095u, true)]
    [InlineData(4096u, false)]
    [InlineData(uint.MaxValue, false)]
    public void Only_a_cache_under_4_GB_is_raised(uint mb, bool want) => Assert.Equal(want, NvidiaCache.NeedsRoom(mb));

    [Fact]
    public void No_driver_and_a_roomy_cache_are_left_alone()
    {
        var f = new Fake { Present = false };
        Assert.Equal(NvidiaCache.Outcome.Absent, Auto(f, Folder()));
        f = new Fake { Mb = 8192 };
        Assert.Equal(NvidiaCache.Outcome.Roomy, Auto(f, Folder()));
        f = new Fake { Mb = null };   // (off)
        Assert.Equal(NvidiaCache.Outcome.Roomy, Auto(f, Folder()));
        Assert.Equal(0, f.Asked);
    }

    [Fact]
    public void An_administrator_raises_it_without_a_prompt()
    {
        var f = new Fake { Mb = 1024, AdminHere = true };
        Assert.Equal(NvidiaCache.Outcome.Raised, Auto(f, Folder()));
        Assert.Equal((1, 0, NvidiaCache.TargetMb), (f.Raises, f.Asked, f.Mb!.Value));
    }

    [Fact]
    public void A_no_is_asked_once_and_noted_and_a_yes_clears_the_note()
    {
        var folder = Folder();
        var f = new Fake { Mb = 1024 };
        Assert.Equal(NvidiaCache.Outcome.Declined, Auto(f, folder));
        Assert.True(File.Exists(NvidiaCache.NotePath(folder)));
        Assert.Equal(NvidiaCache.Outcome.Declined, Auto(f, folder));
        Assert.Equal(1, f.Asked);   // (the note: not asked again)
        File.Delete(NvidiaCache.NotePath(folder));
        f.Accepts = true;
        Assert.Equal(NvidiaCache.Outcome.Raised, Auto(f, folder));
        Assert.False(File.Exists(NvidiaCache.NotePath(folder)));
    }

    [Theory]
    [InlineData("0")]
    [InlineData("off")]
    public void The_switch_off_reads_and_asks_nothing(string sw)
    {
        var f = new Fake { Mb = 1024 };
        Assert.Equal(NvidiaCache.Outcome.Roomy, Auto(f, Folder(), sw));
        Assert.Equal((0, 0, 1024u), (f.Asked, f.Raises, f.Mb!.Value));
    }
}
