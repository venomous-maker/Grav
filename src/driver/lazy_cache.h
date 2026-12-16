#ifndef GRAV_DRIVER_LAZY_CACHE_H
#define GRAV_DRIVER_LAZY_CACHE_H

#include <string>
#include <unordered_set>

namespace grav {

// What the last successful build of a program used of its library generic classes'
// instances (sema/monomorph.h, LazyPlan): the instances it made and the methods of
// them its C kept. Reused only by the same compiler, for the same declarations
// (Program::surfaceHash) and the same standard-library and package code (`library`,
// a hash of their text): then the methods left out were checked, with the same
// types and code, by an earlier build that copied them whole.
namespace lazyCache {
struct Entry {
    unsigned long long surface = 0, library = 0;
    std::unordered_set<std::string> instances, methods;
};
// Fills `out` from the file at `path`; false when there is none or it does not match.
bool load(const std::string &path, unsigned long long surface, unsigned long long library, Entry &out);
void save(const std::string &path, const Entry &entry);
void forget(const std::string &path);
} // namespace lazyCache

} // namespace grav

#endif // GRAV_DRIVER_LAZY_CACHE_H
