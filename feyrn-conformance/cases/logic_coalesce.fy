// test {"ref": "§5", "out": "42\n5\n5\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        v: int? = null;
        Console.log <- v ?? 42;
        v ?= 5;
        Console.log <- v ?? 42;
        v ?= 7;
        Console.log <- v ?? 42;
    }
}
