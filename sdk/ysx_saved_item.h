#pragma once
#include <cstddef>
#include "ysx_ui_service.h"
#include "ysx_save_service.h"

namespace ysx {
// One binding per registered item. Keep the strings and services alive for
// its lifetime. The two save keys must be distinct and scoped to this owner.
struct SavedItem {
    const YsXSaveServiceV1* save;
    const YsXUiServiceV1* ui;
    const char* owner;
    const char* ownedKey;
    const char* readKey;

    bool available() const {
        return save && save->size >= offsetof(YsXSaveServiceV1,get)+sizeof(save->get)
            && save->version==1 && save->get && owner && *owner && ownedKey && *ownedKey;
    }
    bool owned() const {
        int64_t value=0;
        return available() && save->get(owner,ownedKey,&value) && value!=0;
    }
    bool supportsNew() const {
        return ui && ui->struct_size>=offsetof(YsXUiServiceV1,set_item_new)+sizeof(ui->set_item_new)
            && ui->version==YSX_UI_SERVICE_VERSION && ui->set_item_new;
    }
    bool setUsable(uint32_t id,bool enabled) const {
        return id && owner && *owner && ui
            && ui->struct_size>=offsetof(YsXUiServiceV1,set_item_usable)+sizeof(ui->set_item_usable)
            && ui->version==YSX_UI_SERVICE_VERSION && ui->set_item_usable
            && ui->set_item_usable(owner,id,enabled?1:0);
    }
    bool canTrackRead(uint32_t id) const {
        if (!id || !supportsNew() || !readKey || !*readKey || !owned()) return false;
        // Match save_core's ASCII key folding, independent of the process locale.
        auto fold=[](char c) { return c>='A' && c<='Z' ? c+32 : c; };
        const char* a=ownedKey;
        const char* b=readKey;
        while (*a && fold(*a)==fold(*b)) {
            ++a;
            ++b;
        }
        return *a || *b;
    }
    bool syncNew(uint32_t id) const {
        if (!canTrackRead(id)) return false;
        int64_t read=0;
        save->get(owner,readKey,&read);
        return ui->set_item_new(owner,id,read==0)!=0;
    }
    // Call only from the native confirmation callback, never from a preview.
    bool confirm(uint32_t id) const {
        if (!canTrackRead(id)) return false;
        int64_t read=0;
        save->get(owner,readKey,&read);
        if(!read && (save->size<offsetof(YsXSaveServiceV1,set)+sizeof(save->set) ||
            !save->set || !save->set(owner,readKey,1)))return false;
        return ui->set_item_new(owner,id,0)!=0;
    }
    uint64_t grantSerial() const {
        if(!available() || save->size<offsetof(YsXSaveServiceV1,script_grant)+sizeof(save->script_grant)
           || !save->script_grant)return 0;
        return save->script_grant(owner,ownedKey);
    }
};

// Commit only after UI registration succeeds. A zero serial on load resets
// the cursor without replaying a reward for an already owned item.
struct GrantCursor {
    uint64_t previous=0;
    bool consume(uint64_t serial) {
        bool fresh=serial!=0 && serial!=previous;
        previous=serial;
        return fresh;
    }
};
}
