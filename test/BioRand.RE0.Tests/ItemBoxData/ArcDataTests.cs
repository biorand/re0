using IntelOrca.Biohazard.BioRand.RE0.ItemBox;
using IntelOrca.Biohazard.Mt.Arc;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

public sealed class ArcDataTests
{
    [Fact]
    public void GetData_ReturnsTheFilesData()
    {
        var builder = new ArcFile.Builder();
        builder.Add(@"model\a", 1, new byte[] { 1, 2, 3 });
        builder.Add(@"model\a", 2, new byte[] { 4, 5 });
        var arc = builder.ToArcFile();
        Assert.Equal(new byte[] { 4, 5 }, ArcData.GetData(arc, @"model\a", 2));
    }

    [Fact]
    public void GetData_WithoutTheFile_ThrowsInvalidDataExceptionNamingIt()
    {
        // ItemBoxList and ItemBoxModel turn only InvalidDataException (and file errors) into user errors.
        var builder = new ArcFile.Builder();
        builder.Add(@"model\a", 1, new byte[] { 1 });
        var arc = builder.ToArcFile();
        var ex = Assert.Throws<InvalidDataException>(() => ArcData.GetData(arc, @"model\b", 1));
        Assert.Contains(@"model\b", ex.Message);
        Assert.Throws<InvalidDataException>(() => ArcData.GetData(arc, @"model\a", 2)); // another type
    }
}
