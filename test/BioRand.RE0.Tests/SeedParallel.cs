using System.Runtime;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

/// <summary>
/// Serializes test classes that run multi-seed real-map loops so they do not stack concurrent
/// <see cref="Parallel.For"/> loops across xUnit collections, while other test classes still run
/// in parallel.
/// </summary>
[CollectionDefinition(Name)]
public sealed class SeedTestCollection
{
    public const string Name = "RealMapSeeds";
}

/// <summary>
/// Bounded parallel loop for multi-seed tests. Always passes an explicit positive
/// <see cref="ParallelOptions.MaxDegreeOfParallelism"/> so .NET's <c>TaskReplicator</c> does not
/// leave unbounded replicas queued on the ThreadPool during allocation-heavy <c>RouteFinder</c>
/// runs (which otherwise triggers ThreadPool starvation injection and GC thrashing).
/// </summary>
internal static class SeedParallel
{
    /// <summary>
    /// Worker limit for multi-seed loops: up to 8 under Server GC (DATAS), or up to 4 under
    /// single-heap Workstation GC where higher concurrency increases GC contention.
    /// </summary>
    public static int MaxDegreeOfParallelism =>
        Math.Clamp(Environment.ProcessorCount, 1, GCSettings.IsServerGC ? 8 : 4);

    public static void For(int count, Action<int> body) =>
        Parallel.For(0, count, new ParallelOptions { MaxDegreeOfParallelism = MaxDegreeOfParallelism }, body);
}
