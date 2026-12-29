// test {"ref": "§32", "out": "false\ntrue\n", "modes": ["vm", "fbc"]}
class Ticket {
    shared phase Open, Closed;
    public phase Open done (bool~) {
        phase = Closed;
        return true;
    }
}
class Probe {
    main {
        t = new Ticket;
        result: bool~ = t.done;
        Console.log <- result.hasException;
        value: bool = result;
        Console.log <- value;
    }
}
