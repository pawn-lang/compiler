#include <console>
#pragma rational Float

class Weapon {
	name: string = "Fist";
	damage: int = 5;

	constructor(name: string, damage: int) {
		this.name = name;
		this.damage = damage;
	}

	Describe(): string {
		return this.name;
	}
}

class Entity {
	public id: int = 0;
	private secret: int = 99;

	constructor(id: int) {
		this.id = id;
	}

	GetSecret(): int {
		return this.secret;
	}

	SetSecret(v: int) {
		this.secret = v;
	}
}

class Player extends Entity {
	name: string;
	level: int = 1;
	weapon: Weapon;

	constructor(id: int, name: string, level: int = 1) {
		super(id);
		this.name = name;
		this.level = level;
		this.weapon = new Weapon("AK-47", 35);
	}

	LevelUp(amount: int = 1) {
		this.level += amount;
	}

	Greet(): string {
		return "Hello " + this.name;
	}

	GetWeapon(): Weapon {
		return this.weapon;
	}

	destructor() {
		delete this.weapon;
	}
}

stock GetEntityId(e: Entity): int {
	return e.id;
}

main() {
	// 1. Explicit class type + constructor + default args + inheritance (super)
	new p: Player = new Player(42, "Han", 10);
	assert(p.id == 42);
	assert(p.name == "Han");
	assert(p.level == 10);
	assert(p.GetSecret() == 99);
	p.SetSecret(123);
	assert(p.GetSecret() == 123);

	// 2. Method calls & field mutations (+=, ++, =)
	p.LevelUp();
	assert(p.level == 11);
	p.LevelUp(4);
	assert(p.level == 15);
	p.level = 20;
	assert(p.level == 20);
	assert(p.Greet() == "Hello Han");

	// 3. Chained dot operator (field.field, method().method())
	assert(p.weapon.name == "AK-47");
	assert(p.weapon.damage == 35);
	p.weapon.damage = 50;
	assert(p.weapon.damage == 50);
	assert(p.GetWeapon().Describe() == "AK-47");

	// 4. Liskov substitution (passing Player as Entity)
	assert(GetEntityId(p) == 42);

	// 5. Auto-inferred class type: new w = new Weapon(...)
	new w = new Weapon("M4", 40);
	assert(w.name == "M4");
	assert(w.damage == 40);
	delete w;

	// 6. delete calls destructor and frees heap
	delete p;

	// 7. Dot operator on JSON objects (read, chained read, write, array[i].field)
	new data: json = {
		nama: "Han",
		umur: 20,
		alamat: {
			kota: "Gowa",
			kode: 12345
		},
		items: [
			{ title: "Sword", power: 10 },
			{ title: "Shield", power: 5 }
		]
	};
	new jnama: string = data.nama;
	new jumur: int = data.umur;
	new jkota: string = data.alamat.kota;
	new jtitle: string = data.items[0].title;
	assert(jnama == "Han");
	assert(jumur == 20);
	assert(jkota == "Gowa");
	assert(jtitle == "Sword");

	data.umur = 21;
	data.alamat.kota = "Makassar";
	jumur = data.umur;
	jkota = data.alamat.kota;
	assert(jumur == 21);
	assert(jkota == "Makassar");
	print("OOP and dot OK\n");
}
