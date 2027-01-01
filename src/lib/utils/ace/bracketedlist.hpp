#pragma once

#include <etl/optional.h>
#include <etl/string_view.h>
#include <etl/string_utilities.h>

namespace GATAS::BracketedList
{
    /// Strip one pair of brackets. [] yields an empty view. Missing or nested brackets yield nullopt.
    inline etl::optional<etl::string_view> listBody(etl::string_view value)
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
    inline etl::optional<etl::string_view> nextListItem(etl::string_view &remaining)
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
}
