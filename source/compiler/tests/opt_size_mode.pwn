#include <console>

stock Compute(a, b, c, d) {
	new const K = 4;
	new r = (a + b) * K + (c - d);
	if (!r) {
		return 1;
	}
	return r;
}

main() {
	assert(Compute(2, 3, 10, 4) == 26);
	assert(Compute(1, -1, 5, 5) == 1);
	printf("OptSize OK\n");
}
