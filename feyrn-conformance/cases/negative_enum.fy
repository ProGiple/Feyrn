// test {"ref": "§4, 5, 19, 23, 32", "modes": ["check"], "error": "E2001.*(enum)"}
enum Status {
    First;
    Second;
}
class Probe {
    main {
        e = new Status;
    }
}
