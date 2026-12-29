// test {"ref": "§34", "out": "7\n", "modes": ["vm", "fbc", "jit", "aot"]}
class Probe {
    main {
        x: int = 6;
        Console.log <- x + 1;
    }
}
