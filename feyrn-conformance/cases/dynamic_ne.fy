// test {"ref": "§1.3", "out": "true\n", "modes": ["vm", "jit", "aot"]}
class Probe {
    main {
        x: int = 17;
        y: int = 5;
        Console.log <- x != y;
    }
}
