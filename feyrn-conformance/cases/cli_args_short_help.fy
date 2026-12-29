// test {"ref": "FY-035", "out": "-h\n", "modes": ["vm", "fbc"], "args": ["-h"]}
class Probe {
    main {
        -arg args: string[];
        Console.log <- args[0];
    }
}
