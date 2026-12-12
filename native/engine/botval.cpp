// engine/botval.cpp -- see botval.h.
#include "botval.h"

#include <string.h>

namespace openra_port {

namespace {

bool U16(const uint8_t** p, const uint8_t* end, int* v)
{
    if (end - *p < 2)
        return false;
    *v = ((*p)[0] << 8) | (*p)[1];
    *p += 2;
    return true;
}

bool Str16(const uint8_t** p, const uint8_t* end, std::string* s)
{
    int n;
    if (!U16(p, end, &n) || end - *p < n)
        return false;
    s->assign(reinterpret_cast<const char*>(*p), size_t(n));
    *p += n;
    return true;
}

} // namespace

bool BotValRead(const uint8_t** p, const uint8_t* end, BotVal* out, int depth)
{
    if (depth > 12 || *p >= end)
        return false;
    out->tag = char(*(*p)++);
    out->i = 0;
    out->s.clear();
    out->items.clear();
    out->names.clear();
    switch (out->tag)
    {
    case 'N':
        return true;
    case 'B':
        if (*p >= end)
            return false;
        out->i = *(*p)++;
        return true;
    case 'I':
        if (end - *p < 4)
            return false;
        out->i = int32_t((uint32_t((*p)[0]) << 24) | (uint32_t((*p)[1]) << 16) | (uint32_t((*p)[2]) << 8) | uint32_t((*p)[3]));
        *p += 4;
        return true;
    case 'S':
        return Str16(p, end, &out->s);
    case 'L':
    case 'D':
    case 'O':
    {
        int n;
        if (!U16(p, end, &n))
            return false;
        const int count = out->tag == 'D' ? n * 2 : n;
        out->items.resize(size_t(count));
        for (int k = 0; k < count; ++k)
        {
            if (out->tag == 'O')
            {
                std::string name;
                if (!Str16(p, end, &name))
                    return false;
                out->names.push_back(name);
            }
            if (!BotValRead(p, end, &out->items[size_t(k)], depth + 1))
                return false;
        }
        return true;
    }
    }
    return false;
}

const BotVal* BotVal::Field(const char* name) const
{
    if (tag != 'O')
        return NULL;
    for (size_t k = 0; k < names.size(); ++k)
        if (names[k] == name)
            return &items[k];
    return NULL;
}

int BotVal::Int(const char* name, int dflt) const
{
    const BotVal* f = Field(name);
    return f && (f->tag == 'I' || f->tag == 'B') ? f->i : dflt;
}

std::string BotVal::Str(const char* name) const
{
    const BotVal* f = Field(name);
    return f && f->tag == 'S' ? f->s : std::string();
}

void BotVal::Strs(const char* name, std::vector<std::string>* out) const
{
    out->clear();
    const BotVal* f = Field(name);
    if (!f || f->tag != 'L')
        return;
    for (size_t k = 0; k < f->items.size(); ++k)
        if (f->items[k].tag == 'S')
            out->push_back(f->items[k].s);
}

void BotVal::Ints(const char* name, std::vector<int>* out) const
{
    out->clear();
    const BotVal* f = Field(name);
    if (!f || f->tag != 'L')
        return;
    for (size_t k = 0; k < f->items.size(); ++k)
        out->push_back(f->items[k].i);
}

bool BotVal::StrIntPairs(const char* name, std::vector<std::pair<std::string, int> >* out) const
{
    out->clear();
    const BotVal* f = Field(name);
    if (!f || f->tag != 'D')
        return false;
    for (size_t k = 0; k + 1 < f->items.size(); k += 2)
        out->push_back(std::make_pair(f->items[k].s, f->items[k + 1].i));
    return true;
}

} // namespace openra_port
