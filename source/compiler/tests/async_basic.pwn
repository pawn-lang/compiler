#include <console>

new g_order[4];
new g_order_idx = 0;

class PlayerService {
    baseScore: int = 100;

    constructor(b: int) {
        this.baseScore = b;
    }

    async GetTotalScore(bonus: int): int {
        await delay(15);
        return this.baseScore + bonus;
    }

    async GetTag(): string {
        return "PRO";
    }
}

async FetchScore(id: int): int {
    return id * 10;
}

async FetchName(id: int): string {
    if (id == 1) {
        return "Raihan";
    }
    return "Guest";
}

async FetchProfile(id: int): json {
    new score: int = await FetchScore(id);
    new name: string = await FetchName(id);
    new obj: json = {
        id: id,
        name: name,
        score: score
    };
    return obj;
}

async CreateService(base: int): PlayerService {
    new svc: PlayerService = new PlayerService(base);
    return svc;
}

async ConcurrentWorker(id: int, waitMs: int): int {
    g_order[g_order_idx++] = id;
    await delay(waitMs);
    g_order[g_order_idx++] = id * 10;
    return id * 100;
}

async DeferredResolver(t: Task, val: int): int {
    await delay(20);
    task_resolve(t, val);
    return 1;
}

main() {
    // 1. Basic async/await returning int and string
    new s: int = await FetchScore(7);
    assert(s == 70);

    new n: string = await FetchName(1);
    assert(n == "Raihan");

    // 2. Expression chaining with await (+ precedence)
    new sum: int = await FetchScore(2) + await FetchScore(3);
    assert(sum == 50);

    // 3. Nested async/await returning json
    new prof: json = await FetchProfile(1);
    new pname: string = prof.name;
    new pscore: int = prof.score;
    assert(pname == "Raihan");
    assert(pscore == 10);

    // 4. Async function returning a Class + async class method with await delay()
    new svc: PlayerService = await CreateService(200);
    new total: int = await svc.GetTotalScore(45);
    assert(total == 245);
    new tag: string = await svc.GetTag();
    assert(tag == "PRO");

    // 5. TRUE CONCURRENT async/await with VM suspend/resume!
    // Worker 1 sleeps 120ms, Worker 2 sleeps 30ms.
    // Both start immediately (order: 1, 2), then Worker 2 MUST finish BEFORE Worker 1 (order: 20, 10)!
    new w1: Task = ConcurrentWorker(1, 120);
    new w2: Task = ConcurrentWorker(2, 30);
    assert(task_is_done(w1) == false);
    assert(task_is_done(w2) == false);
    new r1: int = await w1;
    new r2: int = await w2;
    assert(r1 == 100);
    assert(r2 == 200);
    assert(g_order[0] == 1);
    assert(g_order[1] == 2);
    assert(g_order[2] == 20);
    assert(g_order[3] == 10);

    // 6. Awaiting a manually resolved deferred Task (resolved asynchronously by another coroutine!)
    new t2: Task = task_new();
    assert(task_is_done(t2) == false);
    new resolver: Task = DeferredResolver(t2, 321);
    new v2: int = await t2;
    assert(v2 == 321);
    assert(task_is_done(t2) == true);
    assert(task_is_ok(t2) == true);
    await resolver;

    // 7. Task rejection and error message
    new t3: Task = task_new();
    assert(task_reject(t3, "network timeout") == true);
    assert(task_is_done(t3) == true);
    assert(task_is_ok(t3) == false);
    new err: string = task_error(t3);
    assert(err == "network timeout");

    // 8. task_resolved helper with string literal
    new t4: Task = task_resolved("hello async");
    new msg: string = await t4;
    assert(msg == "hello async");

    print("Async OK\n");
}
