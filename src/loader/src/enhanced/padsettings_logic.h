#pragma once
// The pad settings' rebuilds moved to the game thread (padsettings.cpp): which calls run at once, and the queue of the
// others. No game or Windows calls, so test/padsettings_test.cpp runs them anywhere.

#include <cstddef>
#include <cstdint>
#include <vector>

namespace enhanced::padsettings
{
    enum class Op : uint8_t
    {
        ControlType,  // sGamePad::setControlType(pad, value)
        KeyboardType, // sGamePad::setKeyboardType(value)
    };

    struct Pending
    {
        Op op = Op::ControlType;
        uint32_t pad = 0; // ControlType's player (0, 1); 0 for KeyboardType
        uint32_t value = 0;

        bool SameSetting(const Pending& o) const { return op == o.op && pad == o.pad; }
        bool operator==(const Pending& o) const { return SameSetting(o) && value == o.value; }
    };

    // A rebuild runs at once before the game thread is known (start-up, before its first frame) and on the game thread
    // between frames; inside the frame's moves (other lines may run on the job threads) and on any other thread it
    // waits for the end of the frame.
    inline bool RunsNow(uint32_t gameThread, uint32_t thread, bool inFrame)
    {
        return gameThread == 0 || (gameThread == thread && !inFrame);
    }

    // The rebuilds asked for off the game thread, in order. A setting asked for again replaces its older request and
    // goes to the end (the Controls page sets the type on every Left/Right, and once more when it closes): the last
    // request of each setting runs once, in the order the last ones came. Each rebuild reads the other halves as they
    // are then, so the final controls are the same in any order.
    class Queue
    {
    public:
        static constexpr size_t kMax = 8; // settings: two control types and the keyboard; more is a bug

        // False when it is full (the request is dropped; the caller logs it).
        bool Push(const Pending& p)
        {
            for (size_t i = 0; i < m_items.size(); i++)
                if (m_items[i].SameSetting(p))
                {
                    m_items.erase(m_items.begin() + static_cast<std::ptrdiff_t>(i));
                    break;
                }
            if (m_items.size() >= kMax)
                return false;
            m_items.push_back(p);
            return true;
        }

        std::vector<Pending> Take()
        {
            std::vector<Pending> out;
            out.swap(m_items);
            return out;
        }

        bool Empty() const { return m_items.empty(); }
        size_t Size() const { return m_items.size(); }

    private:
        std::vector<Pending> m_items;
    };
}
