#ifndef OS_SHELL_CORE_HPP
#define OS_SHELL_CORE_HPP

#include <cstddef>
#include <cstdint>
#include <cstring>

/* Host-testable shell tokenizer and fixed-size command history. */
namespace shell_core {

constexpr size_t kMaxArgs    = 12;
constexpr size_t kHistoryCap = 8;
constexpr size_t kLineMax    = 128;

inline int tokenize(char *line, char *argv[kMaxArgs]) {
    int argc = 0;
    char *p = line;
    while (*p && argc < static_cast<int>(kMaxArgs)) {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
            *p++ = '\0';
        }
        if (!*p) break;
        argv[argc++] = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') {
            ++p;
        }
    }
    return argc;
}

class History {
public:
    void push(const char *line) {
        if (!line || !*line) return;
        if (count_ > 0) {
            size_t last = (head_ + kHistoryCap - 1U) % kHistoryCap;
            if (std::strcmp(entries_[last], line) == 0) {
                return;
            }
        }
        std::strncpy(entries_[head_], line, kLineMax - 1U);
        entries_[head_][kLineMax - 1U] = '\0';
        head_ = (head_ + 1U) % kHistoryCap;
        if (count_ < kHistoryCap) ++count_;
    }

    /* index 0 = most recent */
    const char *get(size_t index) const {
        if (index >= count_) return nullptr;
        size_t slot = (head_ + kHistoryCap - 1U - index) % kHistoryCap;
        return entries_[slot];
    }

    size_t count() const { return count_; }

private:
    char   entries_[kHistoryCap][kLineMax]{};
    size_t head_ = 0;
    size_t count_ = 0;
};

} // namespace shell_core

#endif /* OS_SHELL_CORE_HPP */
