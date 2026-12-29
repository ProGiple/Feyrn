// test {"ref": "Regex", "out": "a##\n"}
import feyrn.util.*;
class Probe {
    main {
        Console.log <- Regex.replace <- "[0-9]", "a12", "#";
    }
}
