#pragma once
#include "ysx_mod_plugin.h"
// UTF-8 borrowed for the call. Never retain pointers into a catalogue.
using YsXWordSink=int(*)(const char*,const char*,void*);
struct YsXWordV1 {
    uint32_t size,version;
    int (*catalogue)(const char* owner,int32_t language,const char* provider,YsXWordSink sink,void* user);
};
