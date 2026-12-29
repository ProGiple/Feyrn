// test {"ref": "FY-018", "out": "C\nB\nA\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        defer always Console.log <- "A";
        defer return Console.log <- "B";
        defer always Console.log <- "C";
        return;
    }
}
