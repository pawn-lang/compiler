#include <console>
#pragma rational Float

new g_int: int = 10;
new g_float: float = 2.5;
new g_bool: bool = true;
new g_str: string = "global";
new g_any: any = "Helo global";
new g_auto = "hai global";

forward Add(a: int, b: int): int;

stock Add(a: int, b: int): int {
	return a + b;
}

stock Greet(name: string): string {
	return "Hi, " + name;
}

stock IsPositive(n: int): bool {
	return n > 0;
}

stock PassFloat(v: float): float {
	return v;
}

stock Identity(x: any): any {
	return x;
}

stock LegacyEcho(x) {
	return x;
}

main() {
	// 1. Strict local variables (with and without space before ':')
	new data: int = 10;
	new spaced : int = 20;
	new f: float = 3.5;
	new b: bool = true;
	new s: string = "Pawn";

	assert(data == 10);
	assert(spaced == 20);
	assert(_:f == _:3.5);
	assert(b == true);
	assert(s == "Pawn");

	data = data + spaced;
	assert(data == 30);
	s += " Strict";
	assert(s == "Pawn Strict");

	// 2. Explicit 'any' accepts all types
	new dyn: any = "Helo";
	new dyn_as_str: string = dyn;
	assert(dyn_as_str == "Helo");

	dyn = 42;
	new dyn_as_int: int = dyn;
	assert(dyn_as_int == 42);

	dyn = 1.25;
	new dyn_as_flt: float = dyn;
	assert(_:dyn_as_flt == _:1.25);

	dyn = false;
	new dyn_as_bool: bool = dyn;
	assert(dyn_as_bool == false);

	dyn = "Back to string";
	dyn_as_str = dyn;
	assert(dyn_as_str == "Back to string");

	// 3. Implicit 'any' when no type annotation is written
	new auto_var = "hai";
	new check_s: string = auto_var;
	assert(check_s == "hai");

	auto_var = 99;
	assert(auto_var == 99);
	auto_var = 4.5;
	auto_var = true;
	auto_var = "lagi";
	check_s = auto_var;
	assert(check_s == "lagi");

	// 4. Globals
	assert(g_int == 10);
	assert(_:g_float == _:2.5);
	assert(g_bool == true);
	assert(g_str == "global");
	new gs1: string = g_any;
	assert(gs1 == "Helo global");
	new gs2: string = g_auto;
	assert(gs2 == "hai global");

	// 5. Classic Pawn tag compatibility
	new Float:old_f = f;
	new f2: float = old_f;
	assert(_:f2 == _:3.5);

	new bool:old_b = b;
	new b2: bool = old_b;
	assert(b2 == true);

	new old_cstr[] = "legacy";
	new s2: string = old_cstr;
	assert(s2 == "legacy");

	// 6. Functions with strict parameters and return types
	new sum: int = Add(data, g_int);
	assert(sum == 40);

	new msg: string = Greet("Raihan");
	assert(msg == "Hi, Raihan");

	new pos: bool = IsPositive(sum);
	assert(pos == true);

	new pf: float = PassFloat(2.0);
	assert(_:pf == _:2.0);

	new id_int: int = Identity(77);
	assert(id_int == 77);
	new id_str: string = Identity("any_ok");
	assert(id_str == "any_ok");

	new leg_str: string = LegacyEcho("legacy_any");
	assert(leg_str == "legacy_any");

	print("Strict types OK\n");
}
