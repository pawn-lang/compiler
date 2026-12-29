#include <console>

new g_destroyed: int = 0;

class Box {
	val: int = 0;

	constructor(v: int) {
		this.val = v;
	}

	destructor() {
		g_destroyed++;
	}

	Get(): int {
		return this.val;
	}

	Set(v: int) {
		this.val = v;
	}
}

new g_box: Box<owned>;
new g_json: json<owned> = { nama: "Global", level: 5 };
new g_str: string<owned> = "HelloGlobal";

stock InitGlobalBox() {
	g_box = new Box(100);
	new gr: Box<borrowed> = g_box;
	assert(gr.Get() == 100);
}

stock UseGlobalBox() {
	{
		new gm: Box<borrowed, mut> = &mut g_box;
		gm.Set(250);
	}
	assert(g_box.Get() == 250);
}

stock MakeOwnedBox(v: int): Box<owned> {
	new b: Box<owned> = new Box(v);
	return move(b);
}

stock ConsumeBox(b: Box<owned>): int {
	new v: int = b.Get();
	return v;
}

stock ReadBox(b: Box<borrowed, const>): int {
	return b.Get();
}

stock MutateBox(b: Box<borrowed, mut>, v: int) {
	b.Set(v);
}

main() {
	// 1. Owned resource + shared borrows + deterministic destruction at scope exit
	{
		new a: Box<owned> = new Box(10);
		new r1: Box<borrowed> = a;
		new r2: Box<borrowed, const> = a;
		assert(r1.Get() == 10);
		assert(r2.Get() == 10);
		assert(ReadBox(a) == 10);
	}

	// 2. Mutable borrow in inner scope, then owner usable again after borrow ends
	{
		new b: Box<owned> = new Box(20);
		{
			new m: Box<borrowed, mut> = &mut b;
			m.val = 25;
		}
		assert(b.Get() == 25);
		MutateBox(&mut b, 30);
		assert(b.Get() == 30);
	}

	// 3. Explicit move() into another owned variable & into a function
	{
		new x: Box<owned> = MakeOwnedBox(42);
		new y: Box<owned> = move(x);
		assert(y.Get() == 42);
		assert(ConsumeBox(move(y)) == 42);
	}

	// 4. Deep clone() of owned JSON and string
	{
		new j1: json<owned> = { nama: "Han", level: 10 };
		new j2: json<owned> = clone(j1);
		j2.level = 99;
		new l1: int = j1.level;
		new l2: int = j2.level;
		assert(l1 == 10);
		assert(l2 == 99);

		new s1: string<owned> = "Pawn";
		new s2: string<owned> = clone(s1);
		assert(s1 == "Pawn");
		assert(s2 == "Pawn");

		new b1: Box<owned> = new Box(123);
		new b2: Box<owned> = clone(b1);
		b2.Set(456);
		assert(b1.Get() == 123);
		assert(b2.Get() == 456);
	}

	// 5. Explicit delete on owned variable (marks destroyed, no double-free at scope exit)
	{
		new d: Box<owned> = new Box(7);
		assert(d.Get() == 7);
		delete d;
	}

	// 6. Local owned deterministic cleanup at scope exit
	{
		new before_cnt: int = g_destroyed;
		{
			new loc: Box<owned> = new Box(55);
			assert(loc.Get() == 55);
		}
		assert(g_destroyed == before_cnt + 1);
	}

	// 7. Global owned persists across function calls (no auto-destroy at scope exit)
	{
		new before_glb: int = g_destroyed;
		InitGlobalBox();
		assert(g_destroyed == before_glb);
		UseGlobalBox();
		assert(g_destroyed == before_glb);
		assert(g_box.Get() == 250);
		delete g_box;
		assert(g_destroyed == before_glb + 1);

		new gl: int = g_json.level;
		assert(gl == 5);
		g_json.level = 15;
		gl = g_json.level;
		assert(gl == 15);
		assert(g_str == "HelloGlobal");
	}

	print("Ownership OK\n");
}
