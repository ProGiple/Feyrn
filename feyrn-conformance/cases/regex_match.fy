// test {"ref": "Regex", "out": "true\n"}
import feyrn.util.*;
class Probe {
    main {
        Console.log <- Regex.matches <- "[a-z]+", "abc";
    }
}
