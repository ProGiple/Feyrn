// test {"ref": "§38 File", "out": "AB\n", "modes": ["vm", "fbc"]}
import feyrn.io.File;
class Probe {
    main {
        f: File = new File <- "notes.txt";
        try {
            f.write <- "A";
            f.append <- "B";
            Console.log <- f.readAll;
        } else {
            Console.log <- "io error";
        }
    }
}
