#include <console>

new g_receipt_dtor: int = 0;

interface Printable {
	Print(): string;
}

interface Discountable {
	GetDiscount(amount: int): int;
}

interface DetailedPrintable extends Printable {
	Summary(): string;
}

class Document {
	title: string;

	constructor(title: string) {
		this.title = title;
	}
}

class Invoice extends Document implements DetailedPrintable, Discountable {
	rate: int = 0;

	constructor(title: string, rate: int) {
		super(title);
		this.rate = rate;
	}

	Print(): string {
		return "Invoice:" + this.title;
	}

	Summary(): string {
		return "Summary(" + this.title + ")";
	}

	GetDiscount(amount: int): int {
		return (amount * this.rate) / 100;
	}
}

class TaxInvoice extends Invoice {
	constructor(title: string, rate: int) {
		super(title, rate);
	}

	override Print(): string {
		return "TaxInvoice:" + this.title;
	}
}

class Receipt implements Printable, Discountable {
	code: string;
	flatDiscount: int = 0;

	constructor(code: string, flatDiscount: int) {
		this.code = code;
		this.flatDiscount = flatDiscount;
	}

	destructor() {
		g_receipt_dtor++;
	}

	Print(): string {
		return "Receipt:" + this.code;
	}

	GetDiscount(amount: int): int {
		return (amount > this.flatDiscount) ? this.flatDiscount : amount;
	}
}

stock RenderPrintable(p: Printable): string {
	return p.Print();
}

stock ComputeDiscount(d: Discountable, amount: int): int {
	return d.GetDiscount(amount);
}

stock RenderSummary(dp: DetailedPrintable): string {
	return dp.Summary();
}

main() {
	new inv: Invoice = new Invoice("INV-01", 10);
	new tax: TaxInvoice = new TaxInvoice("TAX-01", 20);
	new rec: Receipt = new Receipt("RCP-01", 150);

	// 1. Dynamic dispatch via interface-typed variables
	new p1: Printable = inv;
	new p2: Printable = tax;
	new p3: Printable = rec;
	assert(p1.Print() == "Invoice:INV-01");
	assert(p2.Print() == "TaxInvoice:TAX-01");
	assert(p3.Print() == "Receipt:RCP-01");

	// 2. Dynamic dispatch via interface-typed function parameters
	assert(RenderPrintable(inv) == "Invoice:INV-01");
	assert(RenderPrintable(tax) == "TaxInvoice:TAX-01");
	assert(RenderPrintable(rec) == "Receipt:RCP-01");

	// 3. Multiple interfaces & inherited interfaces
	assert(ComputeDiscount(inv, 1000) == 100);
	assert(ComputeDiscount(tax, 1000) == 200);
	assert(ComputeDiscount(rec, 1000) == 150);
	assert(RenderSummary(inv) == "Summary(INV-01)");
	assert(RenderSummary(tax) == "Summary(TAX-01)");

	delete inv;
	delete tax;
	delete rec;
	assert(g_receipt_dtor == 1);

	// 4. Interface-typed <owned> with deterministic virtual destructor
	{
		new ownedP: Printable<owned> = new Receipt("RCP-OWN", 50);
		assert(ownedP.Print() == "Receipt:RCP-OWN");
	}
	assert(g_receipt_dtor == 2);

	print("OOP Interface OK\n");
}
