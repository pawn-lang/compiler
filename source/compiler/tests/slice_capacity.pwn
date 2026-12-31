#include <console>

main() {
	// 1. reserve on nil slice
	new []s;
	s = reserve(s, 64);
	assert(len(s) == 0);
	assert(cap(s) == 64);

	for (new i = 0; i < 10; i++) {
		s = append(s, i * 3);
	}
	assert(len(s) == 10);
	assert(cap(s) == 64);
	assert(s[0] == 0 && s[9] == 27);

	// 2. reserve smaller than current cap is a no-op
	s = reserve(s, 16);
	assert(cap(s) == 64);
	assert(len(s) == 10);

	// 3. reserve larger preserves elements
	s = reserve(s, 128);
	assert(cap(s) == 128);
	assert(len(s) == 10);
	assert(s[5] == 15 && s[9] == 27);

	// 4. shrink_to_fit reduces capacity to exact length
	s = shrink_to_fit(s);
	assert(len(s) == 10);
	assert(cap(s) == 10);
	assert(s[0] == 0 && s[9] == 27);

	// 5. shrink_to_fit on empty reserved slice frees backing buffer
	new []e = make([]int, 0, 32);
	assert(cap(e) == 32);
	e = shrink_to_fit(e);
	assert(len(e) == 0 && cap(e) == 0);

	printf("SliceCapacity OK\n");
}
