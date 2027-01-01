#include "../inidocument.hpp"
#include <cstring>
#include "etl/string_utilities.h"

namespace GATAS
{
namespace
{
using etl::string_view;

constexpr char horizontalSpace[] = " \t";

// These keys contain bracketed lists. The first three also allow an empty list
// to clear configured entries.
constexpr string_view LIST_KEYS[] = {"modules", "defaultPorts", "capabilities", "clients", "ips", "protocols"};
constexpr string_view EMPTY_LIST_KEYS[] = {"clients", "ips", "protocols"};

bool contains(string_view value, const string_view *begin, const string_view *end)
{
    return etl::find(begin, end, value) != end;
}

string_view nextLine(string_view &text)
{
    // Callers supply nonempty text. Keep blank lines for line numbers and edit offsets.
    auto line = *etl::get_token(text, "\n", etl::optional<string_view>{}, false);
    text.remove_prefix(line.size() + (line.size() < text.size()));
    if (!line.empty() && line.back() == '\r')
    {
        line.remove_suffix(1);
    }
    return etl::trim_from_view(line, horizontalSpace);
}

bool validName(string_view name)
{
    if (name.empty() || name.size() > 127)
    {
        return false;
    }
    for (char c : name)
    {
        if (static_cast<unsigned char>(c) <= ' ' || c == '[' || c == ']' || c == '=' || c == '/' || c == '\\')
        {
            return false;
        }
    }
    return true;
}

string_view header(string_view line)
{
    if (line.size() >= 3 && line.front() == '[' && line.back() == ']')
    {
        return line.substr(1, line.size() - 2);
    }
    return {};
}

bool ignored(string_view line)
{
    return line.empty() || line.front() == '#' || line.front() == ';';
}

bool quoted(string_view value)
{
    return value.size() >= 2 && value.front() == '"' && value.back() == '"';
}

struct Assignment
{
    string_view key;
    string_view value;
};

Assignment assignment(string_view line)
{
    if (!ignored(line))
    {
        const auto equals = line.find('=');
        if (equals != string_view::npos)
        {
            return {etl::trim_from_view(line.substr(0, equals), horizontalSpace), line.substr(equals + 1)};
        }
    }
    return {};
}

// Keep the full line, including its terminator, for in-place replacement.
string_view findKey(string_view lines, string_view key)
{
    while (!lines.empty())
    {
        const auto start = lines.data();
        if (assignment(nextLine(lines)).key == key)
        {
            return {start, lines.data()};
        }
    }
    return {};
}

// A path matches only a complete component, including at a virtual parent.
bool matches(string_view name, string_view parent, string_view key)
{
    if (!parent.empty())
    {
        if (name.size() <= parent.size() || name[parent.size()] != '.' || !name.starts_with(parent))
        {
            return false;
        }
        name.remove_prefix(parent.size() + 1);
    }
    return !key.empty() && name.starts_with(key) && (name.size() == key.size() || name[key.size()] == '.');
}
}

// ETL accepts incomplete numbers and accumulates the exponent in a signed int.
bool IniView::validFloat(string_view value)
{
    bool digit = false;
    while (!value.empty())
    {
        const char c = value.front();
        value.remove_prefix(1);
        if (c == 'e' || c == 'E')
        {
            return digit && etl::to_arithmetic<int>(value);
        }
        if (c == ',')
        {
            return false;
        }
        digit |= c >= '0' && c <= '9';
    }
    return digit;
}

IniView IniView::get(etl::string_view key) const
{
    IniView child(text);
    auto remaining = text;
    const size_t start = path.empty() ? 0 : path.size() + 1;
    const size_t end = start + key.size();
    while (!remaining.empty())
    {
        const auto field = assignment(nextLine(remaining));
        if (!matches(field.key, path, key))
        {
            continue;
        }
        child.path = field.key.substr(0, end);
        if (field.key.size() == end)
        {
            auto value = etl::trim_from_view(field.value, horizontalSpace);
            child.scalar = quoted(value) ? value.substr(1, value.size() - 2) : value;
            return child;
        }
    }
    if (child.path.empty())
    {
        if (!sectionName.empty() && !key.empty())
        {
            return IniDocument(documentText).section(sectionName, key);
        }
        child.text = {};
    }
    return child;
}

etl::optional<etl::string_view> IniView::value() const
{
    return scalar;
}

etl::optional<IniDocument::Section> IniDocument::nextSection(etl::string_view &remaining)
{
    while (!remaining.empty())
    {
        const auto start = remaining.data();
        const auto name = header(nextLine(remaining));
        if (name.empty())
        {
            continue;
        }
        const auto body = remaining.data();
        while (!remaining.empty())
        {
            auto next = remaining;
            if (!header(nextLine(next)).empty())
            {
                break;
            }
            remaining = next;
        }
        const auto end = remaining.data();
        return Section{name, {start, static_cast<size_t>(end - start)},
                       IniView({body, static_cast<size_t>(end - body)})};
    }
    return etl::nullopt;
}

etl::optional<etl::string_view> IniDocument::nextKey(etl::string_view &remaining)
{
    while (!remaining.empty())
    {
        const auto field = assignment(nextLine(remaining));
        if (!field.key.empty())
        {
            return field.key;
        }
    }
    return etl::nullopt;
}

etl::string_view IniDocument::sectionText(etl::string_view name) const
{
    auto remaining = text;
    while (auto entry = nextSection(remaining))
    {
        if (entry->name == name)
        {
            return entry->text;
        }
    }
    return {};
}

IniView IniDocument::section(etl::string_view name) const
{
    return section({}, name);
}

IniView IniDocument::section(etl::string_view prefix, etl::string_view name) const
{
    auto remaining = text;
    IniView parent({});
    while (const auto entry = nextSection(remaining))
    {
        if (!matches(entry->name, prefix, name))
        {
            continue;
        }
        const auto length = prefix.empty() ? name.size() : prefix.size() + 1 + name.size();
        if (entry->name.size() == length)
        {
            IniView section = entry->values;
            section.documentText = text;
            section.sectionName = entry->name;
            return section;
        }
        parent.documentText = text;
        parent.sectionName = entry->name.substr(0, length);
    }
    return parent;
}

size_t IniDocument::invalidLine() const
{
    size_t number = 0;
    string_view remaining = text;
    const char *bodyStart = nullptr;
    while (!remaining.empty())
    {
        const char *lineStart = remaining.data();
        const auto line = nextLine(remaining);
        ++number;
        for (char c : line)
        {
            if (static_cast<unsigned char>(c) < ' ' && c != '\t')
            {
                return number;
            }
        }
        if (ignored(line))
        {
            continue;
        }
        if (line.front() == '[')
        {
            const auto name = header(line);
            const IniDocument previous(string_view(text.begin(), static_cast<size_t>(lineStart - text.begin())));
            if (!validName(name) || !previous.sectionText(name).empty())
            {
                return number;
            }
            bodyStart = remaining.data();
            continue;
        }
        const auto field = assignment(line);
        const auto key = field.key;
        if (!bodyStart || !validName(key) || !findKey({bodyStart, lineStart}, key).empty())
        {
            return number;
        }
        // Validate known list-valued settings at upload time, before a malformed
        // value can be interpreted as a missing setting and silently use defaults.
        if (contains(key, std::begin(LIST_KEYS), std::end(LIST_KEYS)))
        {
            const auto body = listBody(etl::trim_from_view(field.value, horizontalSpace));
            if (!body || (contains(key, std::begin(EMPTY_LIST_KEYS), std::end(EMPTY_LIST_KEYS)) &&
                          !etl::trim_from_view(*body, horizontalSpace).empty()))
            {
                return number;
            }
        }
    }
    return 0;
}

bool IniEditor::set(etl::string_view section, etl::string_view key, etl::string_view value)
{
    auto lines = IniDocument(string_view(buffer, length)).sectionText(section);
    if (lines.empty() || !validName(key) || key.front() == '#' || key.front() == ';')
    {
        return false;
    }
    for (char c : value)
    {
        if (static_cast<unsigned char>(c) < ' ' && c != '\t')
        {
            return false;
        }
    }

    nextLine(lines);
    const auto previous = findKey(lines, key);
    const auto start = previous.empty() ? lines.end() : previous.data();
    return replace(start - buffer, previous.size(), key, value);
}

bool IniEditor::replaceSection(etl::string_view section, etl::string_view replacement)
{
    const IniDocument incoming(replacement);
    if (!validName(section) || replacement.empty() || incoming.invalidLine() ||
        incoming.sectionText(section).size() != replacement.size())
    {
        return false;
    }

    const auto previous = IniDocument(string_view(buffer, length)).sectionText(section);
    const auto offset = previous.empty() ? length : previous.data() - buffer;
    return replace(offset, previous.size(), {}, replacement);
}

bool IniEditor::removeSection(etl::string_view section)
{
    const auto previous = IniDocument(string_view(buffer, length)).sectionText(section);
    if (previous.empty())
    {
        return false;
    }
    auto *start = buffer + (previous.data() - buffer);
    std::memmove(start, start + previous.size(), length - (start - buffer) - previous.size() + 1);
    length -= previous.size();
    return true;
}

bool IniEditor::replace(size_t offset, size_t count, etl::string_view key, etl::string_view value)
{
    const bool leadingNewline = offset && buffer[offset - 1] != '\n';
    const bool trailingNewline = value.empty() || value.back() != '\n';
    const bool quote = !key.empty() &&
                       (quoted(value) || etl::trim_from_view(value, horizontalSpace).size() != value.size());
    const size_t prefixSize = key.empty() ? 0 : key.size() + 1;
    const size_t added = leadingNewline + prefixSize + (quote ? 2 : 0) + value.size() + trailingNewline;
    const size_t resultLength = length - count + added;
    if (resultLength >= capacity)
    {
        return false;
    }

    auto *destination = buffer + offset;
    std::memmove(destination + added, destination + count, length - offset - count + 1);
    if (leadingNewline)
    {
        *destination++ = '\n';
    }
    if (!key.empty())
    {
        std::memcpy(destination, key.data(), key.size());
        destination += key.size();
        *destination++ = '=';
    }
    if (quote)
    {
        *destination++ = '"';
    }
    if (!value.empty())
    {
        std::memcpy(destination, value.data(), value.size());
        destination += value.size();
    }
    if (quote)
    {
        *destination++ = '"';
    }
    if (trailingNewline)
    {
        *destination = '\n';
    }
    length = resultLength;
    return true;
}

} // namespace GATAS
