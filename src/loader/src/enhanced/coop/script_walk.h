#pragma once

// Control flow of a room script (.bes2) for a tail: a trigger's thread started part-way, at the
// event op the other PC played (story_glue.cpp, StartDirectTail). A tail inside a subroutine needs
// the frames of the gosubs that lead there, or its `ret` pops below the stack and runs the script
// from its start, into the room's first trigger (often `GameOver`). Pure: the op sizes come from
// the caller (the game's op table in game, a table in the tests); jump and gosub targets are
// big-endian U2 at +2.

#include <algorithm>
#include <cstdint>
#include <vector>

namespace enhanced::coop::story
{
    constexpr unsigned kOpJmp = 0x04, kOpExit = 0x05, kOpJe = 0x06, kOpJl = 0x07, kOpJg = 0x08, kOpLoop = 0x09, kOpLoopReg = 0x0A;
    constexpr unsigned kOpGosub = 0x0D, kOpRet = 0x0E;
    constexpr int32_t kScriptLimit = 0x10000; // pcs are U2
    constexpr int kWalkSteps = 4096;

    inline unsigned ScriptOp(const uint8_t* script, int32_t pc) { return (static_cast<unsigned>(script[pc]) << 8) | script[pc + 1]; }
    inline int32_t ScriptU2(const uint8_t* script, int32_t pc) { return (static_cast<int32_t>(script[pc]) << 8) | script[pc + 1]; }
    inline bool IsScriptJump(unsigned op)
    {
        return op == kOpJmp || op == kOpJe || op == kOpJl || op == kOpJg || op == kOpLoop || op == kOpLoopReg;
    }

    // Whether the code from `from` reaches `pos` without a `ret` or `exit`: follows jmp, the
    // conditional jumps and loops both ways, steps over a nested gosub. `opSize(script, pc)`: the
    // op's size with its opcode, 0 for an unknown opcode (the walk stops there).
    template <class OpSizeFn>
    bool ScriptReaches(const uint8_t* script, int32_t from, int32_t pos, OpSizeFn&& opSize)
    {
        std::vector<int32_t> todo{from};
        std::vector<int32_t> seen;
        for (int n = 0; !todo.empty() && n < kWalkSteps; n++)
        {
            int32_t pc = todo.back();
            todo.pop_back();
            if (pc == pos)
                return true;
            if (pc < 0 || pc >= kScriptLimit || std::find(seen.begin(), seen.end(), pc) != seen.end())
                continue;
            seen.push_back(pc);
            unsigned op = ScriptOp(script, pc);
            int32_t size = opSize(script, pc);
            if (op == kOpRet || op == kOpExit || size <= 0)
                continue;
            if (IsScriptJump(op) && size >= 4)
                todo.push_back(ScriptU2(script, pc + 2));
            if (op != kOpJmp)
                todo.push_back(pc + size);
        }
        return false;
    }

    // The gosubs the trigger can run from `entry`: the code reachable from it (jumps both ways),
    // into the subroutines too (their own gosubs count: a frame two levels down). A trigger's
    // subroutines often sit before its entry in the file (tr0f T6 enters at 0x38F and plays Demo 26
    // in L_02A3, called from 0x3A4), so a straight scan from the entry to the op misses them.
    template <class OpSizeFn>
    std::vector<int32_t> ScriptGosubs(const uint8_t* script, int32_t entry, OpSizeFn&& opSize)
    {
        std::vector<int32_t> sites;
        std::vector<int32_t> todo{entry};
        std::vector<int32_t> seen;
        for (int n = 0; !todo.empty() && n < kWalkSteps; n++)
        {
            int32_t pc = todo.back();
            todo.pop_back();
            if (pc < 0 || pc >= kScriptLimit || std::find(seen.begin(), seen.end(), pc) != seen.end())
                continue;
            seen.push_back(pc);
            unsigned op = ScriptOp(script, pc);
            int32_t size = opSize(script, pc);
            if (op == kOpRet || op == kOpExit || size <= 0)
                continue;
            if (op == kOpGosub && size >= 4)
            {
                sites.push_back(pc);
                todo.push_back(ScriptU2(script, pc + 2));
            }
            if (IsScriptJump(op) && size >= 4)
                todo.push_back(ScriptU2(script, pc + 2));
            if (op != kOpJmp)
                todo.push_back(pc + size);
        }
        std::sort(sites.begin(), sites.end());
        return sites;
    }

    // The gosub (reachable from `entry`, or in the straight run from `entry` to `pos`) whose
    // subroutine reaches `pos` without a `ret`, or -1; the nearest such subroutine start at or below
    // `pos` wins. `sub`: that subroutine's start. Both byte orders of a target are tried, as the
    // choice code reads a jmp.
    template <class OpSizeFn>
    int32_t ScriptCallerGosub(const uint8_t* script, int32_t entry, int32_t pos, int32_t& sub, OpSizeFn&& opSize)
    {
        sub = -1;
        if (script == nullptr || entry < 0 || pos < 0 || entry == pos)
            return -1;
        std::vector<int32_t> sites = ScriptGosubs(script, entry, opSize);
        for (int32_t pc = entry, n = 0; pc < pos && n < kWalkSteps; n++) // the straight run, as before
        {
            int32_t size = opSize(script, pc);
            if (size <= 0)
                break;
            if (ScriptOp(script, pc) == kOpGosub && size >= 4 && std::find(sites.begin(), sites.end(), pc) == sites.end())
                sites.push_back(pc);
            pc += size;
        }
        std::sort(sites.begin(), sites.end());
        int32_t site = -1, best = -1;
        for (int32_t pc : sites)
        {
            int32_t be = ScriptU2(script, pc + 2);
            int32_t le = (static_cast<int32_t>(script[pc + 3]) << 8) | script[pc + 2];
            for (int32_t to : {be, le})
                if (to <= pos && to > best && ScriptReaches(script, to, pos, opSize))
                {
                    best = to;
                    site = pc;
                }
        }
        sub = best;
        return site;
    }
}
