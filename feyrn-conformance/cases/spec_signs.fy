// test {"ref": "§29", "out": "1\n-8\n", "modes": ["vm", "fbc"]}
*packed
frame Pair {
    field f: bit[1] = 1;
    field n: sbit[4] = -8;
}
class Probe {
    main {
        p: Pair = new Pair;
        Console.log <- p.f;
        Console.log <- p.n;
    }
}
