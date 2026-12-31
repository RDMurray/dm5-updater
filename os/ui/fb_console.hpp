#ifndef OS_UI_FB_CONSOLE_HPP
#define OS_UI_FB_CONSOLE_HPP

#include <cstddef>
#include <cstdint>

namespace fb_console {

void init();
void append_text(const char *data, size_t len);
void update_status_bar();

} // namespace fb_console

#endif /* OS_UI_FB_CONSOLE_HPP */
