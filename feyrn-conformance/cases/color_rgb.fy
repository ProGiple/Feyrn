// test {"ref": "§38 Color", "out": "#FFA501FF\n"}
import feyrn.util.*;
class Probe {
    main {
        c = Color.fromHex <- "#FFA501";
        Console.log <- c.toRgbaHex;
    }
}
