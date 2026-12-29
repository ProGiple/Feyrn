// test {"ref": "FY-019", "out": "inner\nouter\n", "probe": true}
class Probe {
    main {
        if true {
            defer return Console.log <- "inner";
        } Console.log <- "outer";
    }
}
