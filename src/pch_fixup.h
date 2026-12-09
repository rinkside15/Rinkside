// Force-included right after the precompiled header (CMakeLists.txt).
//
// clang, Microsoft ABI: a throw records which copy constructor the runtime must
// use to copy the exception object, but that record is not saved in a PCH. A
// throw inside an inline function that comes from the PCH (std::vector's
// _Throw_bad_array_new_length, std::filesystem, std::system_error...) then gets
// "copy bitwise" in its exception tables, which is wrong for a class that owns
// memory (runtime_error's message) and is not what the build without the PCH
// produces. One throw of each such class here, parsed in every source after the
// PCH, records them again. These functions are never called, so they emit nothing.
//
// The list is every class thrown from a non-template function in the PCH's
// headers (clang -ast-dump of the PCH, CXXThrowExpr). Adding a header to the PCH
// can add a class: tools/re/pch_irdiff.py shows it as a difference.
#pragma once

#include <chrono>
#include <filesystem>
#include <format>
#include <ios>
#include <memory>
#include <new>
#include <optional>
#include <stdexcept>
#include <system_error>
#include <typeinfo>
#include <variant>

namespace nhl_pch_fixup {
inline void Throw(const std::bad_alloc& e) { throw e; }
inline void Throw(const std::bad_array_new_length& e) { throw e; }
inline void Throw(const std::bad_cast& e) { throw e; }
inline void Throw(const std::bad_optional_access& e) { throw e; }
inline void Throw(const std::bad_variant_access& e) { throw e; }
inline void Throw(const std::bad_weak_ptr& e) { throw e; }
inline void Throw(const std::runtime_error& e) { throw e; }
inline void Throw(const std::range_error& e) { throw e; }
inline void Throw(const std::system_error& e) { throw e; }
inline void Throw(const std::format_error& e) { throw e; }
inline void Throw(const std::ios_base::failure& e) { throw e; }
inline void Throw(const std::filesystem::filesystem_error& e) { throw e; }
inline void Throw(const std::chrono::nonexistent_local_time& e) { throw e; }
inline void Throw(const std::chrono::ambiguous_local_time& e) { throw e; }
}  // namespace nhl_pch_fixup
