#include <float>

new g_bad_int: int = "hai";
new g_bad_float: float = 10;

stock Add(a: int, b: int): int {
	return a + b;
}

stock Greet(name: string): string {
	return name;
}

stock BadReturn(): int {
	return "nope";
}

main() {
	new a: int = "hai";
	new b: int = 3.14;
	new c: int = true;
	new d: float = 10;
	new e: bool = 1;
	new s: string = 123;

	a = "nope";
	s = 456;

	Add("hai", 2);
	Add(1.5, 2);
	Greet(123);
	BadReturn();

	new wrong: string = Add(1, 2);

	new sink = g_bad_int + a + _:g_bad_float + _:b + _:c + _:d + _:e + _:s + _:wrong;
	#pragma unused sink
}
