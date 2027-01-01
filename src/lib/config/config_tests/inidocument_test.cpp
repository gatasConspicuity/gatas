#include <catch2/catch_test_macros.hpp>
#include "../ace/inidocument.hpp"
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>

TEST_CASE("INI lookup distinguishes prefixes, empty values and dotted sections", "[ini]")
{
    const GATAS::IniDocument ini(
        "[board.radio10]\r\ncs=9\r\n[board.radio1]\r\n# cs=0\r\n; cs=1\r\n"
        "csExtra=3\r\n cs = 7\r\nempty=\r\nclients.10.id=x\r\nclients.1.id=\" a=b \"");
    REQUIRE(0 == ini.invalidLine());
    const auto board = ini.section("board");
    REQUIRE_FALSE(board.get("radio").get("cs").value());
    const auto radio = board.get("radio1");
    REQUIRE(7 == radio.get<int>("cs"));
    REQUIRE(radio.get("empty").value().has_value());
    REQUIRE(radio.get("empty").value()->empty());
    REQUIRE(" a=b " == radio.get("clients").get("1").get("id").value().value_or(""));
    REQUIRE(5 == GATAS::IniDocument("\n[s]\r\n \t \r\n\nbroken").invalidLine());
    REQUIRE(0 == GATAS::IniDocument("[météo]\nclé=1\n").invalidLine());
    REQUIRE(4 == GATAS::IniDocument("[s]\nk=\n# k=1\n k =2").invalidLine());
    REQUIRE(3 == GATAS::IniDocument("[s]\n[t]\n[s]").invalidLine());
    REQUIRE(0 == GATAS::IniDocument("[s]\nk=1\n[t]\nk=2").invalidLine());
    const auto listDocumentText = [](const char *key, const char *value)
    {
        etl::string<128> text("[s]\n");
        text.append(key);
        text.append("=");
        text.append(value);
        text.append("\n");
        return text;
    };
    for (const auto key : {"modules", "defaultPorts", "capabilities", "clients", "ips", "protocols"})
    {
        const bool emptyOnly = etl::string_view(key) == "clients" || etl::string_view(key) == "ips" ||
                               etl::string_view(key) == "protocols";
        const auto validText = listDocumentText(key, emptyOnly ? "[]" : "[one, two]");
        const GATAS::IniDocument valid(validText);
        REQUIRE(0 == valid.invalidLine());

        for (const auto malformed : {"one,two", "[one"})
        {
            const auto malformedText = listDocumentText(key, malformed);
            const GATAS::IniDocument invalid(malformedText);
            REQUIRE(2 == invalid.invalidLine());
        }
    }

    REQUIRE_FALSE(GATAS::IniDocument::listBody("one,two"));
    REQUIRE_FALSE(GATAS::IniDocument::listBody("[one,two"));
    REQUIRE(GATAS::IniDocument::listBody("[one,two]"));
}

TEST_CASE("INI float conversion requires a complete number", "[ini]")
{
    const auto values = GATAS::IniDocument("[s]\na=1e+\nb=.\nc=1e2-3\nd=1e99999999999\ne=-.5e+2\nf=1,2").section("s");
    CHECK_FALSE(values.get<float>("a"));
    CHECK_FALSE(values.get<float>("b"));
    CHECK_FALSE(values.get<float>("c"));
    CHECK_FALSE(values.get<float>("d"));
    CHECK(-50.0f == values.get<float>("e"));
    CHECK_FALSE(values.get<float>("f"));
}

TEST_CASE("INI edits preserve literal values and account for quotes before writing", "[ini]")
{
    char buffer[64] = "[s]\nx=old\n[t]\ny=1";
    GATAS::IniEditor editor(buffer, std::strlen(buffer), sizeof(buffer));
    REQUIRE(editor.set("s", "x", " a=b\t"));
    REQUIRE(editor.set("t", "z", "\"quoted\""));
    const GATAS::IniDocument ini(buffer);
    CHECK(" a=b\t" == ini.section("s").get("x").value().value_or(""));
    CHECK("\"quoted\"" == ini.section("t").get("z").value().value_or(""));
    CHECK(1 == ini.section("t").get<int>("y"));
    char exact[13] = "[s]\nx=1\n";
    GATAS::IniEditor fit(exact, std::strlen(exact), sizeof(exact));
    REQUIRE(fit.set("s", "x", " a "));
    CHECK(etl::string_view(exact) == "[s]\nx=\" a \"\n");
    char tight[12] = "[s]\nx=1\n";
    GATAS::IniEditor bounded(tight, std::strlen(tight), sizeof(tight));
    CHECK_FALSE(bounded.set("s", "x", " a "));
    CHECK(etl::string_view(tight) == "[s]\nx=1\n");
}


TEST_CASE("Malformed INI remains safe to inspect through document APIs", "[ini]")
{
    std::ifstream input("malformed.ini");
    REQUIRE(input.is_open());
    const std::string malformedText((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    const etl::string_view malformed(malformedText.data(), malformedText.size());

    const GATAS::IniDocument document(malformed);
    CHECK(document.invalidLine() != 0);

    const auto sectionText = document.sectionText("broken");
    CHECK(sectionText.empty());
    const auto broken = document.section("broken");
    CHECK_FALSE(broken.get("array").value());
    CHECK_FALSE(broken.get("text").value());
    CHECK_FALSE(broken.get<int>("number"));
    CHECK_FALSE(broken.get<float>("number"));
    CHECK_FALSE(broken.get<bool>("number"));
    CHECK_FALSE(broken.get<etl::string_view>("missing"));
    CHECK_FALSE(GATAS::IniDocument::listBody(broken.get("array").value().value_or("")));

    auto sections = malformed;
    size_t sectionCount = 0;
    while (const auto section = GATAS::IniDocument::nextSection(sections))
    {
        ++sectionCount;
        auto keys = section->text;
        while (GATAS::IniDocument::nextKey(keys))
        {
        }
    }
    CHECK(sectionCount > 0);

    auto items = GATAS::IniDocument::listBody("[one,two").value_or("");
    CHECK_FALSE(GATAS::IniDocument::nextListItem(items));

    char buffer[] = "[broken\narray=[one,two\n";
    GATAS::IniEditor editor(buffer, sizeof(buffer) - 1, sizeof(buffer));
    CHECK_FALSE(editor.set("broken", "array", "[1,2]"));
    CHECK_FALSE(editor.replaceSection("new", "[new]\nkey=value\n"));
    CHECK_FALSE(editor.removeSection("missing"));
    CHECK(editor.size() == sizeof(buffer) - 1);
}
