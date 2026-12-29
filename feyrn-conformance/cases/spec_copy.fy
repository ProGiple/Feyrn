// test {"ref": "§19", "out": "1\n11\n", "modes": ["vm", "fbc"]}
frame Pair {
    field x: int;
    field y: int;
}
class Probe {
    main {
        a: Pair = new {
            x = 1, y = 2
        };
        b = copy a {
            x = 9
        };
        Console.log <- a.x;
        Console.log <- b.x + b.y;
    }
}
