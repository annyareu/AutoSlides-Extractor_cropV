#include <string>
#include "publishfile.h"
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace fs = std::filesystem;
static void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
static void put(const fs::path& p, const char* s) {
    std::ofstream out(p, std::ios::binary);
    out << s;
    check(bool(out), "write fixture");
}
static std::string get(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}
int main() {
    const auto root = fs::temp_directory_path() /
        ("ase-publish-test-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    if (!fs::create_directory(root)) return 1;
    struct Cleanup { fs::path p; ~Cleanup(){std::error_code ec; fs::remove_all(p, ec);} } cleanup{root};
    const auto source = root / fs::u8path(u8"\u0442\u0435\u0441\u0442 \u0432\u0438\u0434\u0435\u043e.mp4");
    const auto staged = root / "temp.mp4";
    put(source, "original");
    put(staged, "first");
    auto r = ASEPublish::publish(staged, source);
    check(!r.error && r.path == ASEPublish::candidate(source, 1), "same-name publish");
    check(get(source) == "original" && get(r.path) == "first", "source/result changed");
    fs::remove(staged);
    put(staged, "second");
    auto next = ASEPublish::publish(staged, source);
    check(!next.error && next.path == ASEPublish::candidate(source, 2), "existing result");
    check(get(r.path) == "first" && get(next.path) == "second", "old result changed");
    fs::remove(staged);
    auto alias = root / "hardlink.mp4";
    std::error_code ec;
    fs::create_hard_link(source, alias, ec);
    if (!ec) {
        put(staged, "third");
        auto a = ASEPublish::publish(staged, alias);
        check(!a.error && a.path != alias && get(alias) == "original" && get(source) == "original", "hardlink alias");
        fs::remove(staged);
    }
    alias = root / "symlink.mp4";
    ec.clear();
    fs::create_symlink(source, alias, ec);
    if (!ec) {
        put(staged, "fourth");
        auto a = ASEPublish::publish(staged, alias);
        check(!a.error && a.path != alias && get(alias) == "original", "symlink alias");
        fs::remove(staged);
        auto dangling = root / "dangling.mp4";
        fs::create_symlink(root / "absent", dangling);
        put(staged, "fifth");
        a = ASEPublish::publish(staged, dangling);
        check(!a.error && a.path != dangling && fs::is_symlink(dangling), "dangling symlink");
        fs::remove(staged);
    }
    const auto requested = root / "race.mp4";
    const auto one = root / "one.mp4", two = root / "two.mp4";
    put(one, "one"); put(two, "two");
    ASEPublish::Result a,b;
    std::thread t1([&]{ a=ASEPublish::publish(one, requested); });
    std::thread t2([&]{ b=ASEPublish::publish(two, requested); });
    t1.join(); t2.join();
    check(!a.error && !b.error && a.path != b.path, "concurrent no-clobber");
    check(get(a.path) == "one" && get(b.path) == "two", "race payload");
    auto bad = ASEPublish::publish(root / "missing", root / "never.mp4");
    check(bool(bad.error) && !fs::exists(root / "never.mp4"), "non-collision failure");
    check(get(source) == "original", "source changed");
    std::cout << "Publication: collisions, aliases where supported, concurrent writers, and I/O error passed\n";
}
