class Item {
	x: int = 1;
}

main() {
	// 1. Use after move
	new a: Item<owned> = new Item();
	new b: Item<owned> = move(a);
	new v1: int = a.x;

	// 2. Borrow mut while shared borrowed
	new c: Item<owned> = new Item();
	new sh: Item<borrowed> = c;
	new mu: Item<borrowed, mut> = &mut c;

	// 3. Mutate through const/shared borrow
	sh.x = 5;

	// 4. Delete borrowed reference
	delete sh;

	// 5. Assign owned without move()
	new d: Item<owned> = b;

	// 6. Overwrite live owned variable
	b = new Item();

	// 7. Static borrowed reference is forbidden
	static s_bad: Item<borrowed>;

	#pragma unused v1, mu, d, s_bad
}

// 8. Global borrowed reference is forbidden
new stock g_bad: Item<borrowed>;
