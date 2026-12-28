class Account {
	public owner: string;
	private balance: int = 100;

	constructor(owner: string) {
		this.owner = owner;
	}

	private SecretReset() {
		this.balance = 0;
	}
}

class Car {
	brand: string = "Sedan";
}

main() {
	new acc: Account = new Account("Han");
	new x: int = acc.balance;
	acc.SecretReset();
	new bad1: Car = acc;
	new bad2: int = acc;
	acc.owner = 123;
	#pragma unused x, bad1, bad2
}
