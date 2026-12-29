// test {"ref": "FY-035", "out": "--vm\n", "modes": ["vm", "fbc"], "args": ["--vm"]}
class Probe {
    main {
        -arg args: string[];
        Console.log <- args[0];
    }
}
