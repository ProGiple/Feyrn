// test {"ref": "FY-037", "out": "A\nB\n", "modes": ["vm", "fbc"]}
import feyrn.util.*;
class Probe {
    main {
        Console.log <- Json.getString <- "{\"k\":\"A\\nB\"}", "k";
    }
}
