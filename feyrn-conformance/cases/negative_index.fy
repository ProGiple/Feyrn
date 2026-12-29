// test {"ref": "§1–5, 18, 29, 31", "modes": ["check"], "error": "E2001.*index"}
class Probe {
    main {
        x: bit[4] = 0;
        Console.log <- x[4];
    }
}
