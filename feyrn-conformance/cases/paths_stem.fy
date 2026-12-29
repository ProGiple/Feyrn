// test {"ref": "Paths (Linux)", "out": "n.t\n"}
import feyrn.io.Paths;
class Probe {
    main {
        Console.log <- Paths.stem <- "x/n.t.txt";
    }
}
