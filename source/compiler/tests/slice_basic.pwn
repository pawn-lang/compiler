#include <console>

new []g_nums;

Sum([]s) {
	new total = 0;
	for (new i = 0; i < len(s); i++) {
		total += s[i];
	}
	return total;
}

[]MakeRange(n) {
	new []res = make([]int, 0, n);
	for (new i = 0; i < n; i++) {
		res = append(res, i * 10);
	}
	return res;
}

main() {
	// 1. nil slice
	new []a;
	assert(a == nil);
	assert(len(a) == 0);
	assert(cap(a) == 0);

	// 2. append to nil slice & variadic append
	a = append(a, 10);
	assert(a != nil);
	assert(len(a) == 1);
	assert(a[0] == 10);

	a = append(a, 20, 30, 40);
	assert(len(a) == 4);
	assert(a[1] == 20 && a[2] == 30 && a[3] == 40);

	// 3. indexing write & compound ops
	a[0] = 5;
	a[1] += 5;
	a[2]++;
	assert(a[0] == 5 && a[1] == 25 && a[2] == 31);

	// 4. make([]T, len) and make([]T, len, cap)
	new []b = make([]int, 3);
	assert(len(b) == 3 && cap(b) == 3);
	assert(b[0] == 0 && b[1] == 0 && b[2] == 0);

	new []c = make([]int, 2, 6);
	assert(len(c) == 2 && cap(c) == 6);
	c[0] = 7;
	c[1] = 8;

	// 5. sub-slicing & Go shared-backing semantics
	new []s1 = []{1, 2, 3, 4, 5};
	assert(len(s1) == 5 && cap(s1) == 5);
	new []sub = s1[1:4];
	assert(len(sub) == 3 && cap(sub) == 4);
	assert(sub[0] == 2 && sub[1] == 3 && sub[2] == 4);
	assert(s1[1:4][2] == 4);

	// Modifying sub modifies s1
	sub[0] = 99;
	assert(s1[1] == 99);

	// s[:2], s[3:], s[:]
	new []p1 = s1[:2];
	assert(len(p1) == 2 && p1[0] == 1 && p1[1] == 99);
	new []p2 = s1[3:];
	assert(len(p2) == 2 && p2[0] == 4 && p2[1] == 5);
	new []p3 = s1[:];
	assert(len(p3) == 5);

	// 6. copy(dst, src)
	new []dst = make([]int, 3);
	new copied = copy(dst, s1);
	assert(copied == 3);
	assert(dst[0] == 1 && dst[1] == 99 && dst[2] == 3);

	// 7. pass to function & return from function
	new []r = MakeRange(5);
	assert(len(r) == 5);
	assert(Sum(r) == 0 + 10 + 20 + 30 + 40);

	// 8. tagged slice
	new Score:[]scores = Score:[]{Score:10, Score:20};
	scores = append(scores, Score:30);
	assert(len(scores) == 3);
	assert(scores[0] == Score:10 && scores[1] == Score:20 && scores[2] == Score:30);

	// 9. global slice & growth
	g_nums = []{};
	assert(len(g_nums) == 0);
	for (new i = 0; i < 20; i++) {
		g_nums = append(g_nums, i);
	}
	assert(len(g_nums) == 20);
	assert(g_nums[19] == 19);

	// 10. Independent clone of slice and sub-slice (does NOT mutate original)
	new []cloned = clone(s1[1:4]);
	assert(len(cloned) == 3 && cloned[0] == 99 && cloned[1] == 3 && cloned[2] == 4);
	cloned[0] = 777;
	assert(s1[1] == 99);
	assert(cloned[0] == 777);

	print("Slice basic OK\n");
}
