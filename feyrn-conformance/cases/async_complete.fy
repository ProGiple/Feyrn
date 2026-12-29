// test {"ref": "§5", "out": "false\n7\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        p: Incoming<int> = new Incoming<int>;
        Console.log <- p.isReady;
        p.complete <- 7;
        Console.log <- p.wait;
    }
}
