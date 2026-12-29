// test {"ref": "FY-037", "out": "out\n", "modes": ["vm", "fbc"]}
import feyrn.util.*;
class Probe {
    main {
        Console.log <- Json.getString <- "{\"obj\":{\"k\":\"in\"},\"k\":\"out\"}", "k";
    }
}
