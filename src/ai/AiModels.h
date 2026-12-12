#pragma once

#include "ai/AiEnv.h"
#include "settings/Theme.h"

#include <QColor>
#include <QString>
#include <iterator>

// The models QODE offers in its pickers (the chat and the inline edit box), per provider; any other id can be typed in.
namespace AiModels {

struct Info {
    const char *id, *label, *hint;
};
inline constexpr Info kClaude[] = {{"claude-opus-5-5", "Claude Opus 5.5", "best for agentic coding"},
                                   {"claude-sonnet-5-5", "Claude Sonnet 5.5", "fast and capable"},
                                   {"claude-haiku-5-5", "Claude Haiku 5.5", "fastest, lowest cost"},
                                   {"claude-fable-5-1", "Claude Fable 5.1", "most capable, highest cost"}};
inline constexpr Info kGemini[] = {{"gemini-3.5-flash-lite", "Gemini 3.5 Flash-Lite", ""},
                                   {"gemini-3.5-flash", "Gemini 3.5 Flash", ""},
                                   {"gemini-3.1-flash-lite", "Gemini 3.1 Flash-Lite", ""},
                                   {"gemini-3.6-flash", "Gemini 3.6 Flash", ""},
                                   {"gemini-3.7-flash", "Gemini 3.7 Flash", ""},
                                   {"gemini-3.8-flash", "Gemini 3.8 Flash", ""},
                                   {"gemini-4-hydrogen", "Gemini 4 Hydrogen", ""}};

inline QString label(const QString &id)
{
    for (const Info &m : kClaude)
        if (id == QLatin1String(m.id))
            return QString::fromLatin1(m.label);
    for (const Info &m : kGemini)
        if (id == QLatin1String(m.id))
            return QString::fromLatin1(m.label);
    return id;
}

// Input tokens a model takes (its context window), 0 when not known. Gemini 3.x and current Claude models (4.6 and later,
// Fable, Mythos) take 1M; Claude 4.5 and older take 200k.
inline int contextWindow(const QString &id)
{
    if (id.startsWith(QLatin1String("gemini-")))
        return 1048576;
    if (!id.startsWith(QLatin1String("claude-")))
        return 0;
    if (id.contains(QLatin1String("fable")) || id.contains(QLatin1String("mythos")))
        return 1000000;
    // claude-<family>-<major>[-<minor>]: a date suffix (8 digits) is not a version
    const QStringList parts = id.split(QLatin1Char('-'));
    int major = -1, minor = 0;
    for (int i = 1; i < parts.size(); ++i) {
        bool ok = false;
        const int n = parts.at(i).toInt(&ok);
        if (!ok || parts.at(i).size() > 2)
            continue;
        if (major < 0)
            major = n;
        else {
            minor = n;
            break;
        }
    }
    if (major < 0)
        return 0;
    return major > 4 || (major == 4 && minor >= 6) ? 1000000 : 200000;
}

inline QString providerIcon(AiEnv::Provider p)
{
    return p == AiEnv::Provider::Claude ? QStringLiteral(":/new-icons/claude.svg") : QStringLiteral(":/new-icons/gemini.svg");
}

inline QColor providerColor(const Theme &t, AiEnv::Provider p)
{
    return p == AiEnv::Provider::Claude ? t.brandClaude : t.brandGemini;
}

} // namespace AiModels
