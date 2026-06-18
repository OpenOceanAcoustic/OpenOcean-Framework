/// @file test_registry_snapshot.cpp — PluginOverlay + RegistrySnapshot 全覆盖测试。
#include "openocean/core/registry/registry_snapshot.hpp"
#include <catch2/catch_test_macros.hpp>
#include <thread>
#include <utility>
using namespace openocean::core;

TEST_CASE("PluginOverlay: 注册+查找", "[core][registry]") {
    PluginOverlay overlay;
    auto r = overlay.register_entry({"custom", 100, "自定义", "Custom"});
    REQUIRE(r.ok());
    auto* e = overlay.find("custom"); REQUIRE(e); REQUIRE(e->id == 100);
}
TEST_CASE("PluginOverlay: 冲突拒绝", "[core][registry]") {
    PluginOverlay overlay;
    REQUIRE(overlay.register_entry({"dup", 1, "重复1", "Test"}).ok());
    auto r2 = overlay.register_entry({"dup", 2, "重复2", "Test"});
    REQUIRE(r2.is_error()); // P1 修复：静默覆盖→冲突拒绝
}
TEST_CASE("PluginOverlay: register_or_replace 显式覆盖", "[core][registry]") {
    PluginOverlay overlay;
    REQUIRE(overlay.register_entry({"key", 1, "旧值", "Test"}).ok());
    overlay.register_or_replace({"key", 2, "新值", "Test"});
    REQUIRE(overlay.find("key")->id == 2);
}
TEST_CASE("PluginOverlay: 线程安全并发注册", "[core][registry]") {
    PluginOverlay overlay;
    bool ok1 = false;
    bool ok2 = false;
    std::thread t1([&]{ ok1 = overlay.register_entry({"a",1,"A","T"}).ok(); });
    std::thread t2([&]{ ok2 = overlay.register_entry({"b",2,"B","T"}).ok(); });
    t1.join(); t2.join();
    REQUIRE(ok1);
    REQUIRE(ok2);
    REQUIRE(overlay.find("a")); REQUIRE(overlay.find("b"));
}
TEST_CASE("RegistrySnapshot: freeze 合并", "[core][registry]") {
    PluginOverlay overlay;
    auto snap = RegistrySnapshot::freeze(BuiltinRegistry::capabilities(), overlay);
    REQUIRE(snap.find("arrivals")); // 内置存在
    REQUIRE(snap.size() == 12); // 仅内置（无插件覆盖）
    REQUIRE(snap.version() == 1);
}
TEST_CASE("RegistrySnapshot: freeze 含插件扩展", "[core][registry]") {
    PluginOverlay overlay;
    REQUIRE(overlay.register_entry({"custom_ai_provider", 200, "AI Provider", "Custom"}).ok());
    auto snap = RegistrySnapshot::freeze(BuiltinRegistry::capabilities(), overlay);
    REQUIRE(snap.find("arrivals")); // 内置
    REQUIRE(snap.find("custom_ai_provider")); // 插件扩展
    REQUIRE(snap.size() >= 13);
}
TEST_CASE("RegistrySnapshot: all_names 稳定顺序", "[core][registry]") {
    auto snap = RegistrySnapshot::freeze(BuiltinRegistry::signal_domains(), PluginOverlay{});
    auto names = snap.all_names(); REQUIRE(names.size() == 5);
    REQUIRE(names[0] == "BeamDomain"); // 按名称排序
}

TEST_CASE("RegistrySnapshot: copy and move keep lookup index valid", "[core][registry]") {
    PluginOverlay overlay;
    REQUIRE(overlay.register_entry({"custom_snapshot", 250, "Custom Snapshot", "Custom"}).ok());
    auto snap = RegistrySnapshot::freeze(BuiltinRegistry::capabilities(), overlay);

    auto copied = snap;
    REQUIRE(copied == snap);
    REQUIRE(copied.find("custom_snapshot"));
    REQUIRE(copied.find("custom_snapshot")->id == 250);

    auto moved = std::move(copied);
    REQUIRE(moved.find("custom_snapshot"));
    REQUIRE(moved.find_by_id(250));
}
