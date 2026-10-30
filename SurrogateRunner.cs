using System;
using System.Runtime.InteropServices;

[ComImport]
[Guid("8895b1c6-b41f-4c1c-a562-0d564250836f")]
[InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
public interface IPreviewHandler {
    void SetWindow(IntPtr hwnd, ref RECT prc);
    void SetRect(ref RECT prc);
    void DoPreview();
    void Unload();
    void SetFocus();
    void QueryFocus(out IntPtr phwnd);
    [PreserveSig]
    int TranslateAccelerator(ref MSG pmsg);
}

[ComImport]
[Guid("b7d14566-0509-4cce-a71f-0a554233bd9b")]
[InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
public interface IInitializeWithFile {
    void Initialize([MarshalAs(UnmanagedType.LPWStr)] string pszFilePath, uint grfMode);
}

[StructLayout(LayoutKind.Sequential)]
public struct RECT { public int left, top, right, bottom; }
[StructLayout(LayoutKind.Sequential)]
public struct MSG { public IntPtr hwnd; public uint message; public UIntPtr wParam; public IntPtr lParam; public uint time; public int pt_x, pt_y; }

public class Program {
    [DllImport("ole32.dll")]
    public static extern int CoCreateInstance(
        ref Guid clsid,
        IntPtr pUnkOuter,
        uint dwClsContext,
        ref Guid riid,
        [MarshalAs(UnmanagedType.IUnknown)] out object ppv);

    [DllImport("user32.dll")]
    public static extern IntPtr GetDesktopWindow();

    public static int Main() {
        Guid clsid = new Guid("D85A7E20-3A2B-4F1E-9C3E-A5B2D1C8E901");
        Guid iid = new Guid("8895b1c6-b41f-4c1c-a562-0d564250836f"); // IPreviewHandler
        object obj;
        // CLSCTX_LOCAL_SERVER = 0x4 (Forces out-of-process prevhost surrogate)
        int hr = CoCreateInstance(ref clsid, IntPtr.Zero, 0x4, ref iid, out obj);
        if (hr != 0) {
            Console.WriteLine("FAIL_SURROGATE: 0x" + hr.ToString("X"));
            return 1;
        }
        Console.WriteLine("SURROGATE_SPAWNED_OK: " + obj.GetType().ToString());

        var initFile = obj as IInitializeWithFile;
        if (initFile != null) {
            initFile.Initialize(@"C:\StarPlayer\test_sample.mp4", 0);
            Console.WriteLine("SURROGATE_INITIALIZED_OK");
        }

        var prev = obj as IPreviewHandler;
        if (prev != null) {
            RECT rc = new RECT { left = 0, top = 0, right = 400, bottom = 300 };
            prev.SetWindow(GetDesktopWindow(), ref rc);
            Console.WriteLine("SURROGATE_SETWINDOW_OK");
            prev.DoPreview();
            Console.WriteLine("SURROGATE_DOPREVIEW_OK");
            prev.Unload();
            Console.WriteLine("SURROGATE_UNLOAD_OK");
        }

        Marshal.ReleaseComObject(obj);
        Console.WriteLine("SURROGATE_ALL_STEPS_SUCCESS");
        return 0;
    }
}
