// test {"ref": "§17", "out": "caught\ndone\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        try {
            ensure false;
        } else {
            Console.log <- "caught";
        } after {
            Console.log <- "done";
        }
    }
}
