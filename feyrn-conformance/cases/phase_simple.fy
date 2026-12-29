// test {"ref": "§32", "out": "1\n", "modes": ["vm", "fbc"]}
scoped class Session {
    phase Open, Active, Closed;
    public phase Open start {
        phase = Active;
    } public phase Active close {
        phase = Closed;
    }
}
class Probe {
    main {
        s = new Session;
        s.start;
        s.close;
        Console.log <- 1;
    }
}
