// test {"ref": "§5", "out": "12\n", "modes": ["vm", "fbc"]}
class Probe {
    async run (int) {
        -arg n: int;
        return n * 4;
    }
    main {
        p: Incoming<int> = run <- 3;
        Console.log <- p.wait;
    }
}
