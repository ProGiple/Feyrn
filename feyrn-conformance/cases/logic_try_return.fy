// test {"ref": "§9", "out": "cleanup\n12\n", "modes": ["vm", "fbc"], "probe": true}
class Probe {
    go (int) {
        try {
            return 12;
        } else {
            return 11;
        } after {
            Console.log <- "cleanup";
        } return 0;
    }
    main {
        Console.log <- go;
    }
}
