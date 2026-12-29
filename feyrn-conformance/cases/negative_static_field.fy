// test {"ref": "§4, 5, 19, 23, 32", "modes": ["check"], "error": "E2001.*(static)"}
class Entry {
    public class-manage field x: int = 1;
}
class Probe {
    main {
        a = new Entry {
            x = 3
        };
    }
}
