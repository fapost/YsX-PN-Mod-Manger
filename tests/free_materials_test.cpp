#include "../plugins/free_materials/plugin.cpp"
#include <cassert>
#include <fstream>
#include <iostream>
#include <vector>

void Check(Table& t, const char* path) {
    std::ifstream f(path, std::ios::binary);
    std::vector<U> data(22 + t.stride * t.count);
    assert(f.read(reinterpret_cast<char*>(data.data()), data.size() * 4));
    const auto orig = data;
    U* rows = data.data() + 22;
    std::vector<uintptr_t> manager(0x22000 / 8);
    uintptr_t base = reinterpret_cast<uintptr_t>(manager.data());
    root = reinterpret_cast<uintptr_t>(&base);
    auto obj = manager.data() + t.offset / 8;
    uintptr_t file[] = {0, 0, reinterpret_cast<uintptr_t>(data.data()), 0, reinterpret_cast<uintptr_t>(data.data()+2)};
    assert(!Sync(t, true));
    obj[1] = reinterpret_cast<uintptr_t>(file);
    obj[2] = uintptr_t(t.count) << 32;
    assert(Locate(t) == rows);
    rows[0]++;
    assert(!Sync(t, true));
    rows[0]--;
    assert(data == orig);
    for (int pass = 0; pass < 3; pass++) {
        assert(Sync(t, true));
        auto freeData = data;
        assert(Sync(t, true) && freeData == data && data != orig);
        std::memcpy(data.data(), orig.data(), orig.size() * sizeof(U));
        assert(Sync(t, true) && data == freeData);
        if (&t == &recipes) {
            assert(t.used == 549);
            assert(rows[329*15+3] == 5101 && rows[329*15+4] == 1);
            assert(rows[329*15+5] == 2051 && rows[329*15+6] == 100 && !rows[329*15+7]);
            assert(!rows[135*15+3] && !rows[828*15+3] && !rows[806*15+3]);
            assert(rows[114*15+3] == 2051 && !rows[114*15+5]);
            for (U i : {30u, 74u, 199u, 477u, 574u, 700u})
                assert(!std::memcmp(rows+i*15, orig.data()+22+i*15, 60));
        } else {
            assert(t.used == 132);
            assert(rows[14*76+38] == 2051 && rows[14*76+39] == 520 && !rows[14*76+40]);
        }
        assert(Sync(t, false) && Sync(t, false) && data == orig);
    }
    assert(Sync(t, true));
    U* foreign = rows + t.changes[0].row * t.stride + t.cost;
    *foreign = 12345;
    assert(!Sync(t, true) && *foreign == 12345);
    assert(!Sync(t, false) && *foreign == 12345);
    std::cout << path << " changed=" << t.used << " PASS\n";
}
int main(int argc, char** argv) {
    assert(argc >= 3);
    Check(recipes, argv[1]);
    for (int i = 2; i < argc; ++i) Check(ships, argv[i]);
}
