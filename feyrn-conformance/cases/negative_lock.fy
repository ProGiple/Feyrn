// test {"ref": "§1–5, 18, 29, 31", "modes": ["check"], "error": "E2001.*lock"}
class Probe {
    main {
        lock x: int = 0;
        x++;
    }
}
