// test {"ref": "FY-048", "modes": ["check"], "props": "props LocalTest { prop strictWarnings { return true; } prop noGcLint { return false; } }"}
class Probe {
    main {
        Console.log <- 4;
    }
}
