// test {"ref": "Regex", "out": "a#2\n"}
import feyrn.util.*;
class Probe {
    main {
        Console.log <- Regex.replaceFirst <- "[0-9]", "a12", "#";
    }
}
