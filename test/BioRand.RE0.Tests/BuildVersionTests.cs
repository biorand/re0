using Xunit;

namespace IntelOrca.Biohazard.BioRand.RE0.Tests;

public class BuildVersionTests
{
    [Theory]
    [InlineData("1.0.0+0123456789abcdef0123456789abcdef01234567", "0123456")]
    [InlineData("1.0.0+abc1234", "abc1234")]
    [InlineData("1.0.0+abc", "abc")]
    [InlineData("1.0.0", "1.0.0")]
    public void FormatBuildVersion_ReturnsShortSha(string informationalVersion, string expected)
    {
        Assert.Equal(expected, Re0Randomizer.FormatBuildVersion(informationalVersion));
    }

    [Fact]
    public void BuildVersion_IsAtMostSevenCharactersWhenFromGit()
    {
        var version = new Re0Randomizer().BuildVersion;
        if (version.Contains('.'))
            return; // built without git metadata
        Assert.InRange(version.Length, 1, 7);
    }
}
