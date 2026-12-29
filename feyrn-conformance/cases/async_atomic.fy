// test {"ref": "§25", "out": "7\ntrue\n9\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        n: AtomicInt = new AtomicInt <- 3;
        n.add <- 4;
        Console.log <- n.get;
        Console.log <- n.compareAndSet <- 7, 9;
        Console.log <- n.get;
    }
}
