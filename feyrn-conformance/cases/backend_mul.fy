// test {"ref": "§34", "out": "12\n", "modes": ["vm", "fbc", "jit", "aot"]}
class Probe {
    main {
        x: int = 6;
        Console.log <- x * 2;
    }
}
