// engine/nothrow.cpp -- abort-only replacements for libstdc++'s functexcept.o.
//
// The tree builds with -fno-exceptions, but std::vector & co. still reference the
// std::__throw_* helpers. The real ones construct exception objects whose libstdc++ code needs
// transactional-memory symbols (_ITM_*) the WarpOS ET_REL link cannot resolve. Defining the whole
// set here means functexcept.o is never pulled in. Reaching any of them is a fatal logic error.
#include <stdlib.h>

namespace std {
void __throw_bad_cast() { abort(); }
void __throw_bad_alloc() { abort(); }
void __throw_bad_typeid() { abort(); }
void __throw_logic_error(const char*) { abort(); }
void __throw_range_error(const char*) { abort(); }
void __throw_domain_error(const char*) { abort(); }
void __throw_length_error(const char*) { abort(); }
void __throw_out_of_range(const char*) { abort(); }
void __throw_bad_exception() { abort(); }
void __throw_runtime_error(const char*) { abort(); }
void __throw_overflow_error(const char*) { abort(); }
void __throw_underflow_error(const char*) { abort(); }
void __throw_invalid_argument(const char*) { abort(); }
void __throw_out_of_range_fmt(const char*, ...) { abort(); }
}
