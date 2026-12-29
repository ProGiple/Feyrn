// test {"ref": "§1–5, 18, 29, 31", "modes": ["check"], "error": "E2001.*(overload|default|argument|any)"}
class Probe {
    go {
        -arg x: int;
        -arg y: int;
        Console.log <- x + y;
    }
    main {
        go <- any, 3;
    }
}
