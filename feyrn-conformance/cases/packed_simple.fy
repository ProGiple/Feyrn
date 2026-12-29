// test {"ref": "FY-053", "out": "0\n2\n", "modes": ["vm", "fbc"]}
*packed
frame Pair {
    field n: bit[4] = 15;
    field other: bit[4] = 2;
}
class Probe {
    main {
        x = new Pair;
        x.n = x.n + 1;
        Console.log <- x.n;
        Console.log <- x.other;
    }
}
