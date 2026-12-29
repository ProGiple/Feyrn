// test {"ref": "§1–5, 18, 29, 31", "modes": ["check"], "error": "E1001.*arguments must"}
class Probe {
    main {
        Console.log <- 1;
        -arg n: int;
    }
}
