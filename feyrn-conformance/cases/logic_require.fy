// test {"ref": "§17", "out": "caught\ndone\n", "modes": ["vm", "fbc"]}
class Probe {
    positive {
        -arg x: int;
        require x > 0;
        Console.log <- x;
    }
    main {
        try {
            positive <- 0;
        } else {
            Console.log <- "caught";
        } after {
            Console.log <- "done";
        }
    }
}
