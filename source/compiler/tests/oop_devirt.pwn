#include <console>

interface ISpeaker {
	Speak(): int;
}

class Animal implements ISpeaker {
	public virtual Speak(): int { return 1; }
}

class Dog extends Animal {
	public override Speak(): int { return 2; }
}

class Cat extends Animal {
	public override Speak(): int { return 3; }
}

stock CallPoly(a: Animal) {
	return a.Speak();
}

main() {
	// 1. Provably concrete owned local (devirtualized even inside loop)
	new d: Animal<owned> = new Dog();
	new sum = 0;
	for (new i = 0; i < 10; i++) {
		sum += d.Speak();
	}
	assert(sum == 20);

	// 2. Provably concrete straight-line local (devirtualized)
	new c: ISpeaker = new Cat();
	assert(c.Speak() == 3);

	// 3. Reassigned inside loop: MUST preserve dynamic dispatch!
	new a: Animal = new Dog();
	new s0 = 0;
	for (new j = 0; j < 2; j++) {
		s0 += a.Speak(); // j=0: Dog(2), j=1: Cat(3)
		a = new Cat();
	}
	assert(s0 == 5);

	// 4. Polymorphic parameter: MUST preserve dynamic dispatch!
	assert(CallPoly(new Animal()) == 1);
	assert(CallPoly(new Dog()) == 2);
	assert(CallPoly(new Cat()) == 3);

	printf("OOP Devirt OK\n");
}
