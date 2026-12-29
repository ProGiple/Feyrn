// test {"ref": "§1–5, 18, 29, 31", "modes": ["check"], "error": "E2001.*shadowing"}
class Probe {
    main {
        x: int = 0;
        if true {
            x: int = 4;
            Console.log <- x;
        }
    }
}
