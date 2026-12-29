// test {"ref": "FY-046", "out": "done\nlast\ncaught\n", "modes": ["vm", "fbc"]}
class Probe {
    work {
        if true {
            defer always Console.log <- "done";
        } defer exception Console.log <- "last";
        ex = new RuntimeException <- "example";
        ex.throw;
    }
    main {
        try {
            work;
        } else {
            Console.log <- "caught";
        }
    }
}
