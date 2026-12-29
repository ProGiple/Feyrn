// test {"ref": "FY-030", "out": "1\n2\n", "modes": ["vm", "fbc", "jit", "aot"]}
class Probe {
    class-manage field foo: int = Probe.init;
    class-manage init (int) {
        Console.log <- 1;
        return 10;
    }
    main {
        Console.log <- 2;
    }
}
