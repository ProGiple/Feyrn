// test {"ref": "§5", "out": "1\n2\n3\n", "modes": ["vm", "fbc", "jit", "aot"]}
class Probe {
    class-manage report (int) {
        -arg n: int;
        Console.log <- n;
        return n;
    }
    main {
        Console.log <- (report <- 1) + (report <- 2);
    }
}
