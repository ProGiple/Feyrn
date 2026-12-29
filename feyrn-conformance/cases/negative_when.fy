// test {"ref": "§4, 5, 19, 23, 32", "modes": ["check"], "error": "E2001.*(Non-exhaustive)"}
enum Status {
    First;
    Second;
}
class Probe {
    main {
        s: Status = Status.First;
        x: int = when s {
            Status.First => 1;
        };
        Console.log <- x;
    }
}
