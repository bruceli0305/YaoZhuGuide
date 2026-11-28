#include "Diagnostics.h"
#include <algorithm>
#include <array>
#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <utility>

namespace yaozhu {
namespace {

struct Message {
    NexusLogLevel level;
    char text[256];
};

std::mutex mutex;
std::array<Message, 32> messages;
size_t messageCount = 0;

}

void LogDiagnostic(NexusLogLevel level, const char* format, ...)
{
    Message message{};
    message.level = level;
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(message.text, sizeof(message.text), format, arguments);
    va_end(arguments);

    std::lock_guard lock(mutex);
    if (messageCount == messages.size()) {
        std::move(messages.begin() + 1, messages.end(), messages.begin());
        --messageCount;
    }
    messages[messageCount++] = message;
}

void DrainDiagnostics(NexusLogFn log)
{
    std::array<Message, messages.size()> pending;
    size_t count;
    {
        std::lock_guard lock(mutex);
        count = std::exchange(messageCount, 0);
        if (!log || !count) return;
        std::copy_n(messages.begin(), count, pending.begin());
    }
    for (size_t i = 0; i < count; ++i) log(pending[i].level, "YaoZhuGuide", pending[i].text);
}

}
