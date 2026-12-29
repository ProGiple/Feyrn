// test {"ref": "§1–5, 18, 29, 31", "modes": ["check"], "error": "E2001.*(Undefined|unknown|before)"}
class Probe {
    main {
        defer always Console.log <- y;
        y: int = 7;
    }
}
