stock TakeJson(j: json) {
	#pragma unused j
}

main() {
	new a: json = 123;
	new b: json = "not_json";
	new c: int = { x: 1 };
	new d: string = [1, 2, 3];
	TakeJson(999);
	#pragma unused a, b, c, d
}
