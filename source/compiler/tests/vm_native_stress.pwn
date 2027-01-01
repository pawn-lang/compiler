#include <console>
native bool:__test_fremove_vm(const name[]) = fremove;

async QuickDouble(v: int): int {
    return v * 2;
}

main() {
    // 1. Task slot recycling: > 2048 async calls must succeed (previously failed at 2048)
    new total: int = 0;
    for (new i = 1; i <= 2500; i++) {
        new r: int = await QuickDouble(i);
        total += r;
    }
    assert(total == 2500 * 2501);

    // 2. Sub-slice safety with reserve() / shrink_to_fit() in VM-native mode
    new []arr = []{1, 2, 3, 4, 5};
    new []sub = arr[1:4];
    arr = reserve(arr, 128);
    assert(cap(arr) == 128 && arr[1] == 2);
    assert(sub[0] == 2 && sub[1] == 3 && sub[2] == 4);
    arr[1] = 88;
    assert(sub[0] == 2);

    new []sub2 = arr[0:3];
    arr = shrink_to_fit(arr);
    assert(cap(arr) == 5 && arr[1] == 88);
    assert(sub2[0] == 1 && sub2[1] == 88 && sub2[2] == 3);

    // 3. 10000 appends must not exhaust VMHeap blocks + slice<owned> cleanup in -V+
    new []big_s = make([]int, 0, 4);
    for (new k = 0; k < 10000; k++) {
        big_s = append(big_s, k);
    }
    assert(len(big_s) == 10000 && big_s[9999] == 9999);
    delete big_s;

    for (new os = 0; os < 500; os++) {
        new []owned_sl<owned> = make([]int, 64);
        owned_sl[0] = os;
        assert(owned_sl[0] == os);
    }

    // 4. JSON overwrite, missing-key reads, and RFC 8259 control-char escaping
    new j: json<owned> = { x: 0 };
    for (new m = 0; m < 5000; m++) {
        j.x = m;
        new none_val: json = j.missing_key;
        assert(json_type(none_val) == 0);
    }
    new xv: int = j.x;
    assert(xv == 4999);

    new ctrl: json<owned> = { msg: "a\x01;b" };
    new serialized: string<owned> = json_stringify(ctrl);
    assert(serialized == "{\"msg\":\"a\\u0001b\"}");

    // 5. Async file I/O with > 32 KB file (40960 bytes)
    new payload: string<owned> = "0123456789"; // 10 chars
    for (new p = 0; p < 12; p++) {
        new grown: string<owned> = payload + payload;
        delete payload;
        payload = move(grown);
    }
    // 10 * 4096 = 40960 chars (> old 32767 VMHeap limit!)
    assert(len(payload) == 40960);
    new wok: bool = await writeFileAsync("_test_vm_async_40k.txt", payload);
    assert(wok == true);
    delete payload;

    new read_back: string<owned> = await readFileAsync("_test_vm_async_40k.txt");
    assert(len(read_back) == 40960);
    __test_fremove_vm("_test_vm_async_40k.txt");

    print("VMNativeStress OK\n");
}
