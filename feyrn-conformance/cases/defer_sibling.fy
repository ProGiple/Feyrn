// test {"ref": "FY-045", "out": "right\ncaught\n", "modes": ["vm", "fbc"]}
class Probe {
    work {
        -arg left: bool;
        if left {
            defer exception Console.log <- "left";
        } else {
            defer exception Console.log <- "right";
            ex = new RuntimeException <- "example";
            ex.throw;
        }
    }
    main {
        try {
            work <- false;
        } else {
            Console.log <- "caught";
        }
    }
}
