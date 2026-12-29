// test {"ref": "§5", "out": "\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        v: string? = "";
        Console.log <- v ?? "fallback";
    }
}
