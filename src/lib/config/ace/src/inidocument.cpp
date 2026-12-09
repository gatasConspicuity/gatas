#include "../inidocument.hpp"
#include <cstring>

namespace GATAS
{
namespace
{
using etl::string_view;

string_view trim(string_view value)
{
    while (!value.empty() && (value.front() == ' ' || value.front() == '\t'))
    {
        value.remove_prefix(1);
    }
    while (!value.empty() && (value.back() == ' ' || value.back() == '\t'))
    {
        value.remove_suffix(1);
    }
    return value;
}

string_view nextLine(string_view &text)
{
    const auto end = text.find('\n');
    auto line = text.substr(0, end);
    text.remove_prefix(end == string_view::npos ? text.size() : end + 1);
    if (!line.empty() && line.back() == '\r')
    {
        line.remove_suffix(1);
    }
    return trim(line);
}

bool validName(string_view name)
{
    if (name.empty() || name.size() > 127)
    {
        return false;
    }
    for (char c : name)
    {
        if (c <= ' ' || c == '[' || c == ']' || c == '=' || c == '/' || c == '\\')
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

etl::optional<string_view> lookup(string_view body, string_view key)
{
    while (!body.empty())
    {
        const auto line = nextLine(body);
        const auto equals = line.find('=');
        if (!line.empty() && line.front() != '#' && line.front() != ';' &&
            equals != string_view::npos && trim(line.substr(0, equals)) == key)
        {
            auto value = trim(line.substr(equals + 1));
            if (value.size() >= 2 && value.front() == '"' && value.back() == '"')
            {
                value = value.substr(1, value.size() - 2);
            }
            return value;
        }
    }
    return etl::nullopt;
}
}

IniView IniView::get(etl::string_view key) const
{
    IniView child(text);
    auto remaining = text;
    const size_t start = path.empty() ? 0 : path.size() + 1;
    const size_t end = start + key.size();
    while (const auto candidate = IniDocument::nextKey(remaining))
    {
        if (key.empty() || candidate->size() < end ||
            (!path.empty() && (!candidate->starts_with(path) || (*candidate)[path.size()] != '.')) ||
            candidate->substr(start, key.size()) != key)
        {
            continue;
        }
        if (candidate->size() == end)
        {
            child.path = *candidate;
            child.scalar = lookup(text, *candidate);
            return child;
        }
        if ((*candidate)[end] == '.')
        {
            child.path = candidate->substr(0, end);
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
        const auto line = nextLine(remaining);
        const auto equals = line.find('=');
        if (!line.empty() && line.front() != '#' && line.front() != ';' && equals != string_view::npos)
        {
            return trim(line.substr(0, equals));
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
    return section(name, {});
}

IniView IniDocument::section(etl::string_view name, etl::string_view child) const
{
    auto remaining = text;
    IniView parent({});
    while (const auto entry = nextSection(remaining))
    {
        if (!entry->name.starts_with(name))
        {
            continue;
        }
        const auto suffix = entry->name.substr(name.size());
        if (!child.empty() && (!suffix.starts_with(".") || !suffix.substr(1).starts_with(child)))
        {
            continue;
        }
        const auto length = child.empty() ? name.size() : name.size() + 1 + child.size();
        if (entry->name.size() == length)
        {
            IniView section = entry->values;
            section.documentText = text;
            section.sectionName = entry->name;
            return section;
        }
        if (entry->name[length] == '.')
        {
            parent.documentText = text;
            parent.sectionName = entry->name.substr(0, length);
        }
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
        if (line.empty() || line.front() == '#' || line.front() == ';')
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
        const auto equals = line.find('=');
        const auto key = trim(line.substr(0, equals));
        if (!bodyStart || equals == string_view::npos || !validName(key) ||
            lookup(string_view(bodyStart, static_cast<size_t>(lineStart - bodyStart)), key))
        {
            return number;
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

    etl::string<128> assignment(key);
    assignment.push_back('=');
    nextLine(lines);
    while (!lines.empty())
    {
        const char *start = lines.data();
        const auto line = nextLine(lines);
        const auto equals = line.find('=');
        if (equals != string_view::npos && trim(line.substr(0, equals)) == key)
        {
            return replace(start - buffer, lines.data() - start, assignment, value);
        }
    }

    return replace(lines.data() - buffer, 0, assignment, value);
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

bool IniEditor::replace(size_t offset, size_t count, etl::string_view prefix, etl::string_view value)
{
    const bool leadingNewline = offset && buffer[offset - 1] != '\n';
    const bool trailingNewline = value.empty() || value.back() != '\n';
    const size_t added = leadingNewline + prefix.size() + value.size() + trailingNewline;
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
    if (!prefix.empty())
    {
        std::memcpy(destination, prefix.data(), prefix.size());
        destination += prefix.size();
    }
    if (!value.empty())
    {
        std::memcpy(destination, value.data(), value.size());
        destination += value.size();
    }
    if (trailingNewline)
    {
        *destination = '\n';
    }
    length = resultLength;
    return true;
}

} // namespace GATAS
