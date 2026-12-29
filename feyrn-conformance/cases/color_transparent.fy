// test {"ref": "§38 Color", "out": "#FF000000\n"}
import feyrn.util.*;
class Probe {
    main {
        c = Color.fromHex <- "#FF000000";
        Console.log <- c.toRgbaHex;
    }
}
