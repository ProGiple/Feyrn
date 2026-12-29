// test {"ref": "§4, 5, 19, 23, 32", "modes": ["check"], "error": "E2001.*(non-terminal phase)"}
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
    }
}
