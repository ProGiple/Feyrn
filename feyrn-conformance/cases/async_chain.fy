// test {"ref": "§5", "out": "42\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        p: Incoming<int> = Incoming.completed <- 21;
        q: Incoming<int> = p.then <- [n] => n * 2;
        Console.log <- q.wait;
    }
}
