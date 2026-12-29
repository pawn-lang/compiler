#include <console>

new g_dtor_doc: int = 0;
new g_dtor_inv: int = 0;

class Document {
	title: string;

	constructor(title: string) {
		this.title = title;
	}

	virtual destructor() {
		g_dtor_doc++;
	}

	virtual GetKind(): string {
		return "Document";
	}

	virtual CalculateFee(amount: int): int {
		return amount;
	}

	// Polymorphic self-dispatch via this.GetKind()
	Describe(): string {
		return this.GetKind() + ":" + this.title;
	}
}

class Invoice extends Document {
	extra: int = 0;

	constructor(title: string, extra: int) {
		super(title);
		this.extra = extra;
	}

	override destructor() {
		g_dtor_inv++;
	}

	override GetKind(): string {
		return "Invoice";
	}

	override CalculateFee(amount: int): int {
		return super.CalculateFee(amount) + this.extra;
	}
}

class TaxInvoice extends Invoice {
	tax: int = 0;

	constructor(title: string, extra: int, tax: int) {
		super(title, extra);
		this.tax = tax;
	}

	override GetKind(): string {
		return "TaxInvoice";
	}

	override CalculateFee(amount: int): int {
		return super.CalculateFee(amount) + this.tax;
	}
}

stock EvalFee(doc: Document, amount: int): int {
	return doc.CalculateFee(amount);
}

stock EvalDesc(doc: Document): string {
	return doc.Describe();
}

main() {
	// 1. Dynamic dispatch through base-typed variables
	new d1: Document = new Document("Memo");
	new d2: Document = new Invoice("INV-01", 50);
	new d3: Document = new TaxInvoice("TAX-01", 50, 25);

	assert(d1.GetKind() == "Document");
	assert(d2.GetKind() == "Invoice");
	assert(d3.GetKind() == "TaxInvoice");

	// 2. Dynamic dispatch through base-typed function parameters & super.Method()
	assert(EvalFee(d1, 1000) == 1000);
	assert(EvalFee(d2, 1000) == 1050);
	assert(EvalFee(d3, 1000) == 1075);

	// 3. Polymorphic self-dispatch (base Describe() calling virtual this.GetKind())
	assert(EvalDesc(d1) == "Document:Memo");
	assert(EvalDesc(d2) == "Invoice:INV-01");
	assert(EvalDesc(d3) == "TaxInvoice:TAX-01");

	// 4. Virtual destructor through delete on base-typed variable
	delete d1;
	assert(g_dtor_doc == 1);
	assert(g_dtor_inv == 0);

	delete d2;
	assert(g_dtor_doc == 1);
	assert(g_dtor_inv == 1);

	delete d3;
	assert(g_dtor_inv == 2); // TaxInvoice inherits Invoice's destructor

	// 5. Virtual destructor with <owned> deterministic scope cleanup
	{
		new ownedBase: Document<owned> = new Invoice("INV-OWN", 10);
		assert(ownedBase.GetKind() == "Invoice");
	}
	assert(g_dtor_inv == 3);

	print("OOP Virtual OK\n");
}
