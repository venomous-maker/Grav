#include "driver/lazy_cache.h"

#include <cstdio>
#include <unistd.h>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace grav::lazyCache {

namespace {
// The compiler that wrote the file: another one may copy and check differently.
const char *stamp() { return GRAV_VERSION " " __DATE__ " " __TIME__; }
} // namespace

bool load(const std::string &path, unsigned long long surface, unsigned long long library, Entry &out) {
    if (path.empty()) return false;
    std::ifstream in(path);
    std::string line;
    if (!std::getline(in, line) || line != stamp()) return false;
    if (!(in >> out.surface >> out.library) || out.surface != surface || out.library != library) return false;
    std::getline(in, line);
    while (std::getline(in, line)) {
        if (line.size() < 3 || line[1] != ' ') continue;
        if (line[0] == 'I') out.instances.insert(line.substr(2));
        else if (line[0] == 'M') out.methods.insert(line.substr(2));
    }
    return !out.instances.empty();
}

void save(const std::string &path, const Entry &entry) {
    if (path.empty()) return;
    std::ostringstream o;
    o << stamp() << "\n" << entry.surface << " " << entry.library << "\n";
    for (const auto &i : entry.instances) o << "I " << i << "\n";
    for (const auto &m : entry.methods) o << "M " << m << "\n";
    // (written whole, then renamed: a build running at the same time reads the old
    // file or the new one, never half of one)
    std::string tmp = path + ".tmp" + std::to_string(::getpid());
    {
        std::ofstream f(tmp, std::ios::binary);
        if (!f) return;
        f << o.str();
        if (!f) { std::remove(tmp.c_str()); return; }
    }
    std::error_code ec;
    std::filesystem::rename(tmp, path, ec);
    if (ec) std::remove(tmp.c_str());
}

void forget(const std::string &path) {
    if (!path.empty()) std::remove(path.c_str());
}

} // namespace grav::lazyCache
