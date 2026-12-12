#include "keys.h"

#include <QList>
#include <QPair>

namespace keys {

namespace {

// Android's KeyEvent codes, under the names a person would guess and under
// Android's own (without the KEYCODE_ prefix).
const QList<QPair<QString, int>> &table() {
    static const QList<QPair<QString, int>> table{
        {"up", 19},          {"down", 20},        {"left", 21},         {"right", 22},        {"ok", 23},
        {"back", 4},         {"home", 3},         {"menu", 82},         {"play", 85},         {"stop", 86},
        {"next", 87},        {"previous", 88},    {"rewind", 89},       {"forward", 90},      {"volup", 24},
        {"voldown", 25},     {"mute", 164},       {"power", 26},        {"sleep", 223},       {"wakeup", 224},
        {"settings", 176},   {"search", 84},      {"info", 165},        {"guide", 172},       {"chup", 166},
        {"chdown", 167},     {"input", 178},      {"enter", 66},        {"delete", 67},       {"escape", 111},
        {"tab", 61},         {"space", 62},
        {"dpad_up", 19},     {"dpad_down", 20},   {"dpad_left", 21},    {"dpad_right", 22},   {"dpad_center", 23},
        {"volume_up", 24},   {"volume_down", 25}, {"volume_mute", 164}, {"media_play_pause", 85},
        {"media_stop", 86},  {"media_next", 87},  {"media_previous", 88}, {"media_rewind", 89},
        {"media_fast_forward", 90}, {"media_play", 126}, {"media_pause", 127}, {"del", 67},
        {"channel_up", 166}, {"channel_down", 167}, {"tv_input", 178},  {"tv_power", 177},    {"captions", 175},
        {"app_switch", 187}, {"all_apps", 284},   {"assist", 219},      {"page_up", 92},      {"page_down", 93},
    };
    return table;
}

} // namespace

int code(const QString &name) {
    QString key = name.trimmed().toLower();
    if (key.startsWith("keycode_"))
        key.remove(0, 8);
    // A lone digit or letter is that key; their codes come in a row.
    if (key.size() == 1) {
        const char c = key[0].toLatin1();
        if (c >= '0' && c <= '9')
            return 7 + (c - '0');
        if (c >= 'a' && c <= 'z')
            return 29 + (c - 'a');
    }
    bool isNumber = false;
    const int number = key.toInt(&isNumber);
    if (isNumber)
        return number > 0 && number < 1000 ? number : -1;
    for (const auto &entry : table())
        if (entry.first == key)
            return entry.second;
    return -1;
}

QStringList names() {
    QStringList names;
    for (const auto &entry : table()) {
        if (entry.first == "dpad_up")
            break;
        names << entry.first;
    }
    return names;
}

} // namespace keys
