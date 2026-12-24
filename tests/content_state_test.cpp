#include "plugins/core_content/plugin.cpp"
#include <cassert>
int main(){
    reserveStem("C9010_cutscene.mdl");
    reserveStem("c90110.mdl");
    assert(occupied["model"].count(9010)&&!occupied["model"].count(9011));
    active.emplace("whitecat_ys9/model.cat",9011);
    assert(lookup("WhiteCat_YS9","model.cat")==9011);
    assert(!lookup("dana_karja","model.cat"));
    assert(lookup("mod_test_arena","whitecat_ys9/model.cat")==9011);
    assert(kind("mod_test_arena/flag.bell")=="flag");
    puts("PASS content namespace and reserved retail stem");
}
