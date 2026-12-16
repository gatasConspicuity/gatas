#ifndef GATAS_INIDOCUMENT_HPP
#define GATAS_INIDOCUMENT_HPP

#include <cmath>
#include <type_traits>
#include "etl/optional.h"
#include "etl/string.h"
#include "etl/string_view.h"
#include "etl/string_utilities.h"
#include "etl/to_arithmetic.h"

namespace GATAS
{

/// Read a section or a key within it. All views borrow the original INI text.
class IniView
{
public:
    explicit IniView(etl::string_view text) : text(text) {}

    /// Follow a key or prefix. For clients.0.ssid use get("clients").get("0").get("ssid").
    IniView get(etl::string_view key) const;
    /// Return the text without surrounding quotes. A missing key yields nullopt, while key= yields an empty view.
    etl::optional<etl::string_view> value() const;
    /// Return the section body without its header, suitable for IniDocument::nextKey().
    etl::string_view body() const { return text; }

    /// Read and convert in one step. Use get<int>("offset").value_or(0) for a default.
    template <typename T>
    etl::optional<T> get(etl::string_view key) const
    {
        return get(key).as<T>();
    }

    /// Convert the current value. Missing or invalid values yield nullopt. Booleans accept true, false, 1 and 0.
    template <typename T>
    etl::optional<T> as() const
    {
        if (!scalar)
        {
            return etl::nullopt;
        }
        const auto raw = *scalar;
        if constexpr (std::is_integral_v<T>)
        {
            if (raw == "true" || raw == "false")
            {
                return static_cast<T>(raw == "true");
            }
        }
        if constexpr (std::is_same_v<T, etl::string_view>)
        {
            return raw;
        }
        else if constexpr (std::is_same_v<T, bool>)
        {
            if (raw == "1" || raw == "0")
            {
                return raw == "1";
            }
        }
        else
        {
            if constexpr (std::is_floating_point_v<T>)
            {
                if (!validFloat(raw))
                {
                    return etl::nullopt;
                }
            }
            const auto parsed = etl::to_arithmetic<T>(raw);
            if (parsed && (!std::is_floating_point_v<T> || std::isfinite(parsed.value())))
            {
                return parsed.value();
            }
        }
        return etl::nullopt;
    }

private:
    static bool validFloat(etl::string_view value);
    friend class IniDocument;
    etl::string_view text;
    etl::string_view path;
    etl::optional<etl::string_view> scalar;
    etl::string_view documentText;
    etl::string_view sectionName;
};

/**
 * @brief Read an INI document directly from its text buffer.
 *
 * Keep the buffer alive and unchanged while using the document or any returned
 * views. Construction does not validate the input. Call invalidLine() first
 * when accepting an edit or upload.
 *
 * @code
 * const GATAS::IniDocument ini(
 *     "[Radio]\n"
 *     "txEnabled = true\n"
 *     "capabilities = [Gfsk868, Lora868]\n");
 *
 * const auto radio = ini.section("Radio");
 * const bool tx = radio.get<bool>("txEnabled").value_or(false); // true
 * const int offset = radio.get<int>("offset").value_or(0);      // missing, so 0
 *
 * const auto list = radio.get("capabilities").value().value_or("[]");
 * auto remaining = GATAS::IniDocument::listBody(list).value_or("");
 * while (const auto item = GATAS::IniDocument::nextListItem(remaining))
 * {
 *     // *item is "Gfsk868" on the first pass and "Lora868" on the second.
 * }
 * @endcode
 */
class IniDocument
{
public:
    struct Section
    {
        etl::string_view name;
        etl::string_view text;
        IniView values;
    };

    explicit IniDocument(etl::string_view text) : text(text) {}
    /// Start with the full document. Each call advances remaining past one section.
    static etl::optional<Section> nextSection(etl::string_view &remaining);
    /// Start with section(name).body(). Each call consumes one key, skipping comments and blank lines.
    static etl::optional<etl::string_view> nextKey(etl::string_view &remaining);

    /// Strip one pair of brackets. [] yields an empty view. Missing or nested brackets yield nullopt.
    static etl::optional<etl::string_view> listBody(etl::string_view value)
    {
        if (value.size() < 2 || value.front() != '[' || value.back() != ']')
        {
            return etl::nullopt;
        }
        const auto body = value.substr(1, value.size() - 2);
        if (body.find_first_of("[]") != etl::string_view::npos)
        {
            return etl::nullopt;
        }
        return body;
    }

    /// Consume the next nonempty item from listBody(), trimming spaces and tabs. Returns nullopt at the end.
    static etl::optional<etl::string_view> nextListItem(etl::string_view &remaining)
    {
        while (!remaining.empty())
        {
            const auto field = remaining.substr(0, remaining.find(','));
            remaining.remove_prefix(field.size() + (field.size() < remaining.size()));
            const auto item = etl::trim_from_view(field, " \t");
            if (!item.empty())
            {
                return item;
            }
        }
        return etl::nullopt;
    }

    /// Return the original text including the section header, or an empty view if absent.
    etl::string_view sectionText(etl::string_view name) const;
    /// Pass the case-sensitive name without brackets. Lookups on a missing section yield no value.
    IniView section(etl::string_view name) const;
    /// Return the first invalid line number, counting from 1, or zero when valid.
    size_t invalidLine() const;

private:
    friend class IniView;
    IniView section(etl::string_view prefix, etl::string_view name) const;
    etl::string_view text;
};

/**
 * @brief Edit a NUL-terminated INI buffer in place.
 *
 * Length excludes the terminator. Capacity includes space for it. Supply keys
 * and replacement text from separate storage. After an edit, construct a new
 * IniDocument from the buffer and size() before looking up values again.
 */
class IniEditor
{
public:
    IniEditor(char *buffer, size_t length, size_t capacity)
        : buffer(buffer), length(length), capacity(capacity) {}

    /// Add or update one key in an existing section.
    bool set(etl::string_view section, etl::string_view key, etl::string_view value);
    /// Replace or append one complete section, including its matching [header].
    bool replaceSection(etl::string_view section, etl::string_view replacement);
    bool removeSection(etl::string_view section);
    size_t size() const { return length; }

private:
    bool replace(size_t offset, size_t count, etl::string_view key, etl::string_view value);

    char *buffer;
    size_t length;
    size_t capacity;
};

} // namespace GATAS

#endif
