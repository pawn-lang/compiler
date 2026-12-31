#include <console>

stock TestNegatedBranch(flag) {
	if (!flag) {
		return 10;
	}
	return 20;
}

stock TestNestedElseIf(x) {
	new res = 0;
	if (x == 1) {
		res = 100;
	} else if (x == 2) {
		res = 200;
	} else if (x == 3) {
		res = 300;
	} else {
		res = 400;
	}
	return res;
}

stock TestLoopBreakContinue() {
	new sum = 0;
	for (new i = 0; i < 10; i++) {
		if (i == 3) {
			continue;
		} else if (i == 7) {
			break;
		} else {
			sum += i;
		}
	}
	return sum; // 0+1+2+4+5+6 = 18
}

stock TestUnreachableAfterReturn(x) {
	if (x > 0) {
		return x + 1;
		x = 999; // unreachable
	}
	while (0) {
		x = 888; // dead loop
	}
	return x;
}

stock TestGotoPreserved(x) {
	if (x == 1) {
		goto target_lbl;
	}
	return 0;
target_lbl:
	return 77;
}

main() {
	assert(TestNegatedBranch(0) == 10);
	assert(TestNegatedBranch(1) == 20);
	assert(TestNestedElseIf(1) == 100);
	assert(TestNestedElseIf(2) == 200);
	assert(TestNestedElseIf(3) == 300);
	assert(TestNestedElseIf(9) == 400);
	assert(TestLoopBreakContinue() == 18);
	assert(TestUnreachableAfterReturn(5) == 6);
	assert(TestUnreachableAfterReturn(0) == 0);
	assert(TestGotoPreserved(1) == 77);
	assert(TestGotoPreserved(2) == 0);
	printf("CFG Opt OK\n");
}
