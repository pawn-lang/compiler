#include <console>

new g_log = 0;

class Resource {
	id: int = 0;
	constructor(i: int) { this.id = i; }
	virtual destructor() { g_log = g_log * 10 + this.id; }
}

class QuietRes extends Resource {
	constructor(i: int) { super(i); }
}

class LoudRes extends Resource {
	constructor(i: int) { super(i); }
	override destructor() { g_log = g_log * 10 + this.id + 5; }
}

stock TestReturnPreservesPri(): int {
	new r1: Resource<owned> = new Resource(1);
	new r2: Resource<owned> = new LoudRes(2);
	return r1.id + r2.id + 39; // 42, while r2 (7) then r1 (1) destroyed
}

main() {
	{
		new a: Resource<owned> = new Resource(1);
		new b: Resource<owned> = new LoudRes(2);
		assert(a.id == 1 && b.id == 2);
	}
	assert(g_log == 71); // reverse order: LoudRes(2+5=7), then Resource(1)

	g_log = 0;
	new ret = TestReturnPreservesPri();
	assert(ret == 42);
	assert(g_log == 71);

	printf("OwnCleanupOpt OK\n");
}
