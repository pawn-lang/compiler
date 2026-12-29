interface Printable {
	Print(): string;
}

class Incomplete implements Printable {
	x: int = 0;
}

class Plain {
	x: int = 0;
}

main() {
	new bad1: Printable = new Printable();
	new plain: Plain = new Plain();
	new bad2: Printable = plain;
	#pragma unused bad1, bad2
}
