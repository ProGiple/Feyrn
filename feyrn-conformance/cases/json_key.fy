// test {"ref": "FY-037", "out": "ok\n", "modes": ["vm", "fbc"]}
import feyrn.util.*;
class Probe {
    main {
        Console.log <- Json.getString <- "{\"\\u006b\":\"ok\"}", "k";
    }
}
