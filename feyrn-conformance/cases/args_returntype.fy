// test {"ref": "§8", "out": "12\n3.5\n", "modes": ["vm", "fbc"]}
class Probe {
    pick (int) => 12;
    pick (double) => 3.5;
    main {
        a: int = pick;
        b: double = pick;
        Console.log <- a;
        Console.log <- b;
    }
}
