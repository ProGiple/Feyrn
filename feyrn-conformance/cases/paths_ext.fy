// test {"ref": "Paths (Linux)", "out": ".txt\n"}
import feyrn.io.Paths;
class Probe {
    main {
        Console.log <- Paths.extension <- "x/n.t.txt";
    }
}
