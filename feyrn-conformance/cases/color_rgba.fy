// test {"ref": "§38 Color", "out": "#11122233\n"}
import feyrn.util.*;
class Probe {
    main {
        c = Color.fromHex <- "#11122233";
        Console.log <- c.toRgbaHex;
    }
}
