// test {"ref": "FY-035", "out": "--help\n", "modes": ["vm", "fbc"], "args": ["--help"]}
class Probe {
    main {
        -arg args: string[];
        Console.log <- args[0];
    }
}
