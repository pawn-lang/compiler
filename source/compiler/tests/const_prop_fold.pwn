#include <console>

new g_side_calls = 0;

stock SideEffect(v) {
	g_side_calls++;
	return v;
}

stock TestIdentities(x) {
	new a = x + 0;
	new b = 0 + x;
	new c = x - 0;
	new d = x * 1;
	new e = 1 * x;
	new f = x / 1;
	new g = x | 0;
	new h = x ^ 0;
	new i = x & -1;
	new j = x << 0;
	new k = x >> 0;
	new l = x >>> 0;
	assert(a == x && b == x && c == x && d == x && e == x && f == x);
	assert(g == x && h == x && i == x && j == x && k == x && l == x);

	assert((x * -1) == -x);
	assert((x / -1) == -x);
	assert((x * 8) == (x << 3));
	assert((x << 2) == (x * 4));
	new u = 0x80000000;
	new neg16 = -16;
	assert((u >>> 1) == 0x40000000);
	assert((neg16 >> 2) == -4);

	// Side effects must still run when multiplying/anding by 0
	new z1 = SideEffect(123) * 0;
	new z2 = SideEffect(456) & 0;
	assert(z1 == 0 && z2 == 0);
	assert(g_side_calls == 2);
	return 1;
}

stock TestConstProp() {
	new const A = 10;
	new const B = 20;
	new sum = A + B * 2;
	assert(sum == 50);

	new r = 0;
	if (1) {
		r = 100;
	} else {
		r = 999;
	}
	assert(r == 100);

	if (0) {
		r = 888;
	} else {
		r = 200;
	}
	assert(r == 200);
	return 1;
}

main() {
	TestIdentities(7);
	TestConstProp();
	printf("ConstPropFold OK\n");
}
