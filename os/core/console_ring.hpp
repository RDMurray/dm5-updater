#ifndef OS_CORE_CONSOLE_RING_HPP
#define OS_CORE_CONSOLE_RING_HPP

#include <cstddef>
#include <cstdint>
#include <cstring>

/* Host-testable circular byte buffer (64 KiB default) for persistent boot/runtime logs. */
template <size_t Cap = 65536>
class LogRing {
public:
    void clear() {
        head_ = 0;
        size_ = 0;
        dropped_ = 0;
    }

    void append(const char *data, size_t len) {
        if (!data || len == 0) return;
        for (size_t i = 0; i < len; ++i) {
            buf_[head_] = data[i];
            head_ = (head_ + 1U) % Cap;
            if (size_ < Cap) {
                ++size_;
            } else {
                ++dropped_;
            }
        }
    }

    void append_cstr(const char *s) {
        if (s) append(s, std::strlen(s));
    }

    size_t size() const { return size_; }
    size_t capacity() const { return Cap; }
    size_t dropped() const { return dropped_; }

    /* Copy oldest-to-newest bytes into out (up to max_len). Returns bytes copied. */
    size_t copy_out(char *out, size_t max_len) const {
        if (!out || max_len == 0 || size_ == 0) return 0;
        size_t to_copy = (size_ < max_len) ? size_ : max_len;
        size_t start = (head_ + Cap - to_copy) % Cap;
        size_t first = Cap - start;
        if (first > to_copy) first = to_copy;
        std::memcpy(out, buf_ + start, first);
        if (to_copy > first) {
            std::memcpy(out + first, buf_, to_copy - first);
        }
        return to_copy;
    }

    /* Stream oldest-to-newest chunks to a writer callback. */
    template <typename Writer>
    void replay(Writer &&write_fn) const {
        if (size_ == 0) return;
        size_t start = (head_ + Cap - size_) % Cap;
        size_t first = Cap - start;
        if (first > size_) first = size_;
        write_fn(buf_ + start, first);
        if (size_ > first) {
            write_fn(buf_, size_ - first);
        }
    }

private:
    char   buf_[Cap]{};
    size_t head_ = 0;
    size_t size_ = 0;
    size_t dropped_ = 0;
};

#endif /* OS_CORE_CONSOLE_RING_HPP */
