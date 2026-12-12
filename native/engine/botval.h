// engine/botval.h -- the self-describing value tree of PackBuilder's "bot3" entry (D2kBot3.cs): every bot module's Info
// fields as the C# reflection saw them. Bot packages read their module's settings through the typed getters below
// (a missing field answers the default given: the module's own C# default is the pack's value, so a default is only
// a safety net for hand-built fixtures).
#ifndef OPENRA_NATIVE_ENGINE_BOTVAL_H
#define OPENRA_NATIVE_ENGINE_BOTVAL_H

#include <stddef.h>
#include <stdint.h>
#include <string>
#include <utility>
#include <vector>

namespace openra_port {

struct BotVal
{
    char tag;                         // 'N' null, 'B' bool, 'I' int, 'S' string, 'L' list, 'D' dictionary, 'O' object
    int32_t i;                        // B, I
    std::string s;                    // S
    std::vector<BotVal> items;        // L: the elements; D: key, value, key, value ...; O: the field values
    std::vector<std::string> names;   // O: the field names

    BotVal() : tag('N'), i(0) {}

    // 'O': the named field or NULL.
    const BotVal* Field(const char* name) const;
    int Int(const char* name, int dflt) const;                 // 'I' / 'B' field
    bool Bool(const char* name, bool dflt) const { return Int(name, dflt ? 1 : 0) != 0; }
    std::string Str(const char* name) const;                   // 'S' field, "" otherwise
    void Strs(const char* name, std::vector<std::string>* out) const;   // 'L' of 'S' (an absent / null field: empty)
    void Ints(const char* name, std::vector<int>* out) const;           // 'L' of 'I'
    // 'D' with string keys and int values, in enumeration order; false for a null / absent field.
    bool StrIntPairs(const char* name, std::vector<std::pair<std::string, int> >* out) const;
};

// Reads one value at p (big-endian, the D2kBot3 writer's format); false on truncated / malformed data.
bool BotValRead(const uint8_t** p, const uint8_t* end, BotVal* out, int depth = 0);

} // namespace openra_port

#endif
