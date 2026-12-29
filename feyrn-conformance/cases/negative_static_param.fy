// test {"ref": "§1–5, 18, 29, 31", "modes": ["check"], "error": "E2001.*Non-lazy"}
class Probe {
    main {
        -arg y: int;
        class-manage x: int = y;
        Console.log <- x;
    }
}
