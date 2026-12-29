// test {"ref": "§19", "out": "10\n9\n", "modes": ["vm", "fbc"]}
frame Point {
    field x: int;
}
class Probe {
    main {
        a = new Point {
            x = 10
        };
        b = copy a {
            x = 9
        };
        Console.log <- a.x;
        Console.log <- b.x;
    }
}
