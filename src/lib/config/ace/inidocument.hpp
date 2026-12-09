#ifndef GATAS_INIDOCUMENT_HPP
#define GATAS_INIDOCUMENT_HPP

#include <cmath>
#include <type_traits>
#include "etl/optional.h"
#include "etl/string.h"
#include "etl/string_view.h"
#include "etl/to_arithmetic.h"

namespace GATAS
{

class IniView
{
public:
    explicit IniView(etl::string_view text) : text(text) {}

    IniView get(etl::string_view key) const;
    etl::optional<etl::string_view> value() const;
    etl::string_view body() const { return text; }

    template <typename T>
    etl::optional<T> get(etl::string_view key) const
    {
        return get(key).as<T>();
    }

    template <typename T>
    etl::optional<T> as() const
    {
        const auto raw = value();
        if (!raw)
        {
            return etl::nullopt;
        }
        if constexpr (std::is_same_v<T, etl::string_view>)
        {
            return raw;
        }
        else
        {
            if (*raw == "true" || *raw == "false")
            {
                if constexpr (std::is_integral_v<T>)
                {
                    return static_cast<T>(*raw == "true");
                }
            }
            if constexpr (!std::is_same_v<T, bool>)
            {
                const auto parsed = etl::to_arithmetic<T>(*raw);
                if (parsed)
                {
                    if constexpr (!std::is_floating_point_v<T>)
                    {
                        return parsed.value();
                    }
                    else if (std::isfinite(parsed.value()))
                    {
                        return parsed.value();
                    }
                }
            }
            else
            {
                if (*raw == "1" || *raw == "0")
                {
                    return *raw == "1";
                }
            }
            return etl::nullopt;
        }
    }

private:
    friend class IniDocument;
    etl::string_view text;
    etl::string_view path;
    etl::optional<etl::string_view> scalar;
    etl::string_view documentText;
    etl::string_view sectionName;
};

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
    static etl::optional<Section> nextSection(etl::string_view &remaining);
    static etl::optional<etl::string_view> nextKey(etl::string_view &remaining);

    // The span includes the section header. An empty view indicates a missing section.
    etl::string_view sectionText(etl::string_view name) const;
    IniView section(etl::string_view name) const;
    // Returns the first invalid line, or zero when valid.
    size_t invalidLine() const;

private:
    friend class IniView;
    IniView section(etl::string_view name, etl::string_view child) const;
    etl::string_view text;
};

// Operates on a NUL-terminated buffer. Input views must refer to separate storage.
class IniEditor
{
public:
    IniEditor(char *buffer, size_t length, size_t capacity)
        : buffer(buffer), length(length), capacity(capacity) {}

    bool set(etl::string_view section, etl::string_view key, etl::string_view value);
    bool replaceSection(etl::string_view section, etl::string_view replacement);
    bool removeSection(etl::string_view section);
    size_t size() const { return length; }

private:
    bool replace(size_t offset, size_t count, etl::string_view prefix, etl::string_view value);

    char *buffer;
    size_t length;
    size_t capacity;
};

} // namespace GATAS

#endif
