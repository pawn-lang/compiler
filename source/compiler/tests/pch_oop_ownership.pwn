#include <console>

interface Describable {
    Describe(): string;
}

class BaseItem implements Describable {
    public name: string;
    private weight: int = 10;

    constructor(n: string, w: int) {
        this.name = n;
        this.weight = w;
    }

    virtual Describe(): string {
        return this.name;
    }

    GetWeight(): int {
        return this.weight;
    }
}

stock MakeOwnedItem(n: string, w: int): BaseItem<owned> {
    new it: BaseItem<owned> = new BaseItem(n, w);
    return move(it);
}

#pragma cache_point

class SpecialItem extends BaseItem {
    bonus: int = 5;

    constructor(n: string, w: int, b: int) {
        super(n, w);
        this.bonus = b;
    }

    override Describe(): string {
        return "Special:" + this.name;
    }

    Total(): int {
        return this.GetWeight() + this.bonus;
    }
}

main() {
    new it: BaseItem<owned> = MakeOwnedItem("Sword", 15);
    assert(it.Describe() == "Sword");
    assert(it.GetWeight() == 15);

    new sp: BaseItem<owned> = new SpecialItem("Shield", 20, 7);
    assert(sp.Describe() == "Special:Shield");
    assert(sp.GetWeight() == 20);

    new d: Describable<borrowed> = sp;
    assert(d.Describe() == "Special:Shield");

    print("PCH OOP Ownership OK\n");
}
