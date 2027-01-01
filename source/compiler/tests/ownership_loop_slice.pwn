#include <console>

new g_dtor_count: int = 0;

class Tracked {
    id: int = 0;

    constructor(v: int) {
        this.id = v;
    }

    destructor() {
        g_dtor_count++;
    }

    Get(): int {
        return this.id;
    }
}

stock TestEarlyReturn(flag: bool): int {
    new a: Tracked<owned> = new Tracked(10);
    if (flag) {
        new b: Tracked<owned> = new Tracked(20);
        return b.Get() + a.Get();
    }
    return a.Get();
}

main() {
    // 1. Owned cleanup on continue and break inside nested blocks
    g_dtor_count = 0;
    for (new i = 0; i < 6; i++) {
        new outer: Tracked<owned> = new Tracked(i);
        if (i == 1 || i == 3) {
            new inner_c: Tracked<owned> = new Tracked(100 + i);
            assert(inner_c.Get() == 100 + i);
            continue;
        }
        if (i == 4) {
            new inner_b: Tracked<owned> = new Tracked(200);
            assert(inner_b.Get() == 200);
            break;
        }
        assert(outer.Get() == i);
    }
    // Iterations 0..4 create 5 'outer', i=1 & i=3 create 2 'inner_c', i=4 creates 1 'inner_b' => 8 total
    assert(g_dtor_count == 8);

    // 2. Early return destroys both inner and outer owned vars without breaking fallthrough path
    g_dtor_count = 0;
    assert(TestEarlyReturn(true) == 30);
    assert(g_dtor_count == 2);
    assert(TestEarlyReturn(false) == 10);
    assert(g_dtor_count == 3);

    // 3. slice<owned> deterministic cleanup frees backing buffer (2000 x 100 cells > 65536 __rt_heap!)
    for (new k = 0; k < 2000; k++) {
        new []buf<owned> = make([]int, 100);
        buf[0] = k;
        buf[99] = k * 2;
        assert(buf[0] == k && buf[99] == k * 2);
    }

    // 4. Explicit delete on slice<owned>, string<owned>, json<owned> frees backing storage
    for (new m = 0; m < 1000; m++) {
        new []sl<owned> = make([]int, 80);
        sl[0] = m;
        delete sl;

        new st: string<owned> = "abcdefghijklmnopqrstuvwxyz0123456789";
        assert(st == "abcdefghijklmnopqrstuvwxyz0123456789");
        delete st;

        new js: json<owned> = { a: m, b: "hello", c: [1, 2, 3] };
        new av: int = js.a;
        assert(av == m);
        delete js;
    }

    print("OwnershipLoopSlice OK\n");
}
