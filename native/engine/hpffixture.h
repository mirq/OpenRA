#ifndef OPENRA_NATIVE_ENGINE_HPFFIXTURE_H
#define OPENRA_NATIVE_ENGINE_HPFFIXTURE_H
#include <stdio.h>
namespace openra_port {
class SimWorld;
// native/tests/hpf: reads the query part ("<id> <sx>,<sy> <tx>,<ty> <I|A>") of each line of
// `queries` (the C# expected file) and writes the native answer in the same line format.
bool WriteHpfFixture(SimWorld& world, FILE* queries, FILE* out);
}
#endif
