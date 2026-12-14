// Checks the decomp layout of src/game and src/mt (biorand/re0#184, the wiki's Loader Code Layout page):
//  * a wrapper is one line, `R Class::name(...) { [return] interop::call<0xADDRESS, &Class::name>(...); }`,
//    and the function it names is the one it is in;
//  * the wrappers of a .cpp go up in address order;
//  * every address given to interop::call or interop::ref is in an @address tag of a header, and no address is
//    given twice, nor tagged twice.
// Runs anywhere: it only reads the sources.

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <regex>
#include <set>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace
{
    int s_failures;

    void Fail(const fs::path& file, int line, const std::string& message)
    {
        std::fprintf(stderr, "%s:%d: %s\n", file.generic_string().c_str(), line, message.c_str());
        s_failures++;
    }

    std::vector<std::string> ReadLines(const fs::path& file)
    {
        std::vector<std::string> lines;
        std::ifstream in(file);
        std::string line;
        while (std::getline(in, line))
        {
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            lines.push_back(line);
        }
        return lines;
    }

    unsigned long Parse(const std::string& hex)
    {
        return std::stoul(hex, nullptr, 16);
    }

    std::string Hex(unsigned long value)
    {
        char buf[16];
        std::snprintf(buf, sizeof(buf), "0x%lX", value);
        return buf;
    }

    struct Use
    {
        fs::path file;
        int line;
    };
}

int main()
{
    const fs::path root = LAYOUT_SOURCE_DIR;
    std::vector<fs::path> files;
    for (const char* dir : {"game", "mt"})
    {
        if (!fs::exists(root / dir))
            continue;
        for (const auto& entry : fs::recursive_directory_iterator(root / dir))
        {
            auto ext = entry.path().extension();
            if (entry.is_regular_file() && (ext == ".h" || ext == ".cpp"))
                files.push_back(entry.path());
        }
    }
    if (files.empty())
    {
        std::fprintf(stderr, "no sources under %s\n", root.generic_string().c_str());
        return 1;
    }

    const std::regex tag(R"(///\s*@address\s+(0x[0-9A-Fa-f]+))");
    const std::regex callAny(R"(interop::call<)");
    const std::regex wrapper(
        R"(^\s*[\w:<>*&, ]+?\s[*&]?([\w:]+)\s*\([^{}]*\)\s*(?:const\s*)?\{\s*(?:return\s+)?interop::call<(0x[0-9A-Fa-f]+),\s*&([\w:]+)>\(.*\);\s*\}\s*$)");
    const std::regex refUse(R"(interop::ref<[^>]*>\((0x[0-9A-Fa-f]+)\))");

    std::map<unsigned long, Use> tagged;
    std::map<unsigned long, Use> used;
    for (const auto& file : files)
    {
        auto lines = ReadLines(file);
        unsigned long last = 0;
        for (int i = 0; i < static_cast<int>(lines.size()); i++)
        {
            const auto& line = lines[i];
            std::smatch m;
            if (file.extension() == ".h" && std::regex_search(line, m, tag))
            {
                unsigned long address = Parse(m[1]);
                auto [it, added] = tagged.emplace(address, Use{file, i + 1});
                if (!added)
                    Fail(file, i + 1, Hex(address) + " is also tagged at " + it->second.file.generic_string() + ":" +
                                          std::to_string(it->second.line));
            }

            std::vector<unsigned long> addresses;
            if (std::regex_search(line, callAny))
            {
                if (!std::regex_match(line, m, wrapper))
                {
                    Fail(file, i + 1, "interop::call outside a one-line wrapper");
                    continue;
                }
                if (m[1] != m[3])
                    Fail(file, i + 1, m[1].str() + " calls with the signature of " + m[3].str());
                unsigned long address = Parse(m[2]);
                if (file.extension() == ".cpp")
                {
                    if (address <= last)
                        Fail(file, i + 1, Hex(address) + " comes after " + Hex(last) + ": keep the wrappers in address order");
                    last = address;
                }
                addresses.push_back(address);
            }
            for (auto it = std::sregex_iterator(line.begin(), line.end(), refUse); it != std::sregex_iterator(); ++it)
                addresses.push_back(Parse((*it)[1]));

            for (unsigned long address : addresses)
            {
                auto [it, added] = used.emplace(address, Use{file, i + 1});
                if (!added)
                    Fail(file, i + 1, Hex(address) + " is also used at " + it->second.file.generic_string() + ":" +
                                          std::to_string(it->second.line));
            }
        }
    }

    for (const auto& [address, use] : used)
    {
        if (tagged.find(address) == tagged.end())
            Fail(use.file, use.line, Hex(address) + " has no @address tag in a header");
    }

    std::printf("%zu files, %zu addresses tagged, %zu used\n", files.size(), tagged.size(), used.size());
    if (s_failures != 0)
    {
        std::fprintf(stderr, "%d failure(s)\n", s_failures);
        return 1;
    }
    std::printf("all passed\n");
    return 0;
}
