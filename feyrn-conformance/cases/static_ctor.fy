// test {"ref": "FY-030", "out": "1\n2\n", "modes": ["vm", "fbc", "jit", "aot"]}
class Probe {
    class-manage constructor {
        Console.log <- 1;
    }
    main {
        Console.log <- 2;
    }
}
