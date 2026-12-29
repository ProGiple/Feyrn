// test {"ref": "§1–5, 18, 29, 31", "modes": ["check"], "error": "E1001.*Positional"}
class Probe {
    go {
        -arg x: int;
        -arg y: int;
        Console.log <- x + y;
    }
    main {
        go <- x: 1, 2;
    }
}
