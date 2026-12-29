// test {"ref": "§38 JSON", "out": "true\n"}
import feyrn.util.*;
class Probe {
    main {
        Console.log <- Json.isValid <- "[1,2,3]";
    }
}
