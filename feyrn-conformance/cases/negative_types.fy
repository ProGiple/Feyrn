// test {"ref": "§1–5, 18, 29, 31", "modes": ["check"], "error": "E2001.*explicit"}
class Probe {
    main {
        x: int = 2;
        y: double = 4.0;
        Console.log <- x + y;
    }
}
