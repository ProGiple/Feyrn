// test {"ref": "Paths (Linux)", "out": "y.txt\n"}
import feyrn.io.Paths;
class Probe {
    main {
        Console.log <- Paths.fileName <- "x/y.txt";
    }
}
