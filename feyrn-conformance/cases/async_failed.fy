// test {"ref": "§5", "out": "true\ntrue\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        p: Incoming<int> = Incoming.failed <- "no";
        Console.log <- p.isReady;
        Console.log <- p.isFailed;
    }
}
