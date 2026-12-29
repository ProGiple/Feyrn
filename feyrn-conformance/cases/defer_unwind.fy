// test {"ref": "§18", "out": "exc\nalways\ncaught\n", "modes": ["vm", "fbc"]}
class Probe {
    work {
        defer always Console.log <- "always";
        defer exception Console.log <- "exc";
        defer return Console.log <- "return";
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
