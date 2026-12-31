#include <console>

// Removable: standalone dead stock
stock DeadStandalone(x) {
	return x * 17 + 99;
}

// Removable: dead self-recursive function
stock DeadSelfRec(n) {
	if (n <= 0) return 1;
	return n * DeadSelfRec(n - 1);
}

// Removable: dead mutually recursive cycle
stock DeadPing(n) {
	if (n <= 0) return 0;
	return DeadPong(n - 1) + 1;
}

stock DeadPong(n) {
	if (n <= 0) return 0;
	return DeadPing(n - 1) + 2;
}

// Non-removable: helper reachable from public callback
stock PublicHelper(x) {
	return x + 5;
}

forward OnCustomCallback(v);
public OnCustomCallback(v) {
	return PublicHelper(v);
}

// Non-removable: referenced indirectly via __addressof
stock IndirectTarget(x) {
	return x * 2;
}

// Non-removable: called directly from main
stock LiveCalc(x) {
	return x + 40;
}

main() {
	new addr = __addressof(IndirectTarget);
	assert(addr != 0);
	assert(LiveCalc(2) == 42);
	printf("DCE OK\n");
}
