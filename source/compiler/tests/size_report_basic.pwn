#include <console>

stock UnusedHelper(x) {
	return x * 3 + 1;
}

stock UsedHelper(x) {
	return x + 10;
}

main() {
	new v = UsedHelper(32);
	assert(v == 42);
	printf("SizeReport OK\n");
}
