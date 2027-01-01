#include <console>
native bool:__test_fremove_nl(const name[]) = fremove;

main() {
    // 1. Sub-slice safety when parent calls reserve() or shrink_to_fit() (no UAF)
    new []arr = []{10, 20, 30, 40, 50};
    new []sub = arr[1:4];
    assert(len(sub) == 3 && sub[0] == 20 && sub[2] == 40);

    arr = reserve(arr, 64);
    assert(cap(arr) == 64 && arr[1] == 20 && arr[3] == 40);
    // sub must remain intact after parent reallocated
    assert(sub[0] == 20 && sub[1] == 30 && sub[2] == 40);
    arr[1] = 999;
    assert(sub[0] == 20);

    new []sub2 = arr[0:3];
    arr = shrink_to_fit(arr);
    assert(cap(arr) == 5 && arr[1] == 999);
    assert(sub2[0] == 10 && sub2[1] == 999 && sub2[2] == 30);

    // 2. Repeated append() reuses header & releases old backing buffer (no heap exhaustion)
    new []grow = make([]int, 0, 4);
    for (new i = 0; i < 4000; i++) {
        grow = append(grow, i);
    }
    assert(len(grow) == 4000);
    assert(grow[0] == 0 && grow[3999] == 3999);

    // 3. Repeated JSON key overwrites & missing-key reads must not exhaust __rt_heap
    new obj: json<owned> = { counter: 0, label: "init" };
    for (new j = 0; j < 2000; j++) {
        obj.counter = j;
        obj.label = "updated";
        new miss: json = obj.does_not_exist;
        assert(json_type(miss) == 0);
    }
    new final_c: int = obj.counter;
    assert(final_c == 1999);

    // 4. Large file read (20 KB) must not leak O(N^2) in __file_read
    new big: string<owned> = "0123456789abcdef"; // 16 chars
    for (new d = 0; d < 10; d++) {
        new next: string<owned> = big + big;
        delete big;
        big = move(next);
    }
    // 16 * 1024 = 16384 chars
    assert(len(big) == 16384);
    assert(writeFile("_test_big_compat.txt", big) == true);
    delete big;

    new loaded: string<owned> = readFile("_test_big_compat.txt");
    assert(len(loaded) == 16384);
    __test_fremove_nl("_test_big_compat.txt");

    print("CompatNoLeak OK\n");
}
