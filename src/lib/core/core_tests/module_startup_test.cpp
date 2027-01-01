#include <catch2/catch_test_macros.hpp>
#include "ace/basemodule.hpp"

namespace
{
    class StartupModule : public BaseModule
    {
    public:
        static constexpr const char *NAME = "StartupTest";
        bool fail = false;
        bool advertisedDuringStart = false;

        explicit StartupModule(etl::imessage_bus &bus, etl::string_view provider = NAME) : BaseModule(bus, provider) {}

        GATAS::PostConstruct postConstruct() override { return GATAS::PostConstruct::OK; }
        void start() override
        {
            advertisedDuringStart = moduleStatus(moduleIndex(NAME)).result == GATAS::PostConstruct::OK;
            if (fail)
            {
                setModuleStatus(NAME, GATAS::PostConstruct::TASK_ERROR);
            }
        }
        void getData(etl::string_stream &, const etl::string_view) const override {}
    };
    constexpr etl::array<BaseModule::ModuleDefinition, 1> testModules{{{StartupModule::NAME, false}}};
}

TEST_CASE("Module registration uses the result reported during start", "[startup]")
{
    etl::message_bus<4> bus;
    BaseModule::registerModules(testModules);
    StartupModule module(bus);
    SECTION("successful start registers the module afterwards")
    {
        REQUIRE(module.startAndRegister(StartupModule::NAME) == GATAS::PostConstruct::OK);
        REQUIRE_FALSE(module.advertisedDuringStart);
        REQUIRE(BaseModule::moduleStatus(0).module == &module);
    }
    SECTION("failure survives an earlier registry snapshot")
    {
        const auto snapshot = BaseModule::moduleStatus(0);
        module.fail = true;
        REQUIRE(module.startAndRegister(StartupModule::NAME) == GATAS::PostConstruct::TASK_ERROR);
        REQUIRE(snapshot.result == GATAS::PostConstruct::NA);
        const auto &status = BaseModule::moduleStatus(0);
        REQUIRE(status.result == GATAS::PostConstruct::TASK_ERROR);
        REQUIRE(status.module == nullptr);
        REQUIRE_FALSE(module.advertisedDuringStart);
    }
}

TEST_CASE("Provider lookup uses the registered device slot", "[startup]")
{
    etl::message_bus<4> bus;
    xSemaphoreTakeValue = pdTRUE;
    BaseModule::registerModules(testModules);
    {
        StartupModule module(bus, "_Provider");
        REQUIRE(GATAS::PostConstruct::CONFIG_ERROR == module.startAndRegister("Unknown"));
        REQUIRE(GATAS::PostConstruct::OK == module.startAndRegister(StartupModule::NAME));
        REQUIRE(&module == BaseModule::moduleByName(module, "_Provider"));
        REQUIRE(&module == BaseModule::moduleByName(module, StartupModule::NAME));
    }
    REQUIRE(1 == BaseModule::registeredModules().size());
    REQUIRE(1 == BaseModule::moduleIndex("_Provider"));
    REQUIRE(nullptr == BaseModule::moduleStatus(0).module);
    REQUIRE(GATAS::PostConstruct::NA == BaseModule::moduleStatus(0).result);
}
