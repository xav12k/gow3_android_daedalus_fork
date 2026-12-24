// gow3: inside a scope a failed assertion throws instead of ending the game. Used while one shader
// is translated: that shader is skipped and reported, the rest of the picture goes on.
#pragma once

class AssertThrowScope {
public:
    AssertThrowScope() { ++depth; }
    ~AssertThrowScope() { --depth; }
    AssertThrowScope(const AssertThrowScope&) = delete;
    AssertThrowScope& operator=(const AssertThrowScope&) = delete;
    static bool Active() { return depth != 0; }

private:
    static thread_local int depth;
};
