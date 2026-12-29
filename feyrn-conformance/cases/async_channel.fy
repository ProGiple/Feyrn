// test {"ref": "§25", "out": "15\ntrue\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        ch: Channel<int> = new Channel<int>;
        t: Thread = Thread.spawnNoGc <- ([] => {
            ch.send <- 15;
            ch.close;
        });
        Console.log <- ch.receive;
        t.join;
        Console.log <- ch.isClosed;
    }
}
