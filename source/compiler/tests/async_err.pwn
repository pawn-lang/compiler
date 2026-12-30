async FetchScore(id: int): int {
    return id * 10;
}

async FetchName(): string {
    return "Han";
}

main() {
    new a: int = FetchScore(5);
    new b: string = FetchName();
    new c: Task = 123;
    #pragma unused a, b, c
}
