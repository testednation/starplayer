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
public struct RECT {
    public int left, top, right, bottom;
}

[StructLayout(LayoutKind.Sequential)]
public struct MSG {
    public IntPtr hwnd;
    public uint message;
    public UIntPtr wParam;
    public IntPtr lParam;
    public uint time;
    public int pt_x, pt_y;
}

public class Program {
    [DllImport("user32.dll")]
    public static extern IntPtr GetDesktopWindow();

    public static int Main(string[] args) {
        try {
            Guid clsid = new Guid("D85A7E20-3A2B-4F1E-9C3E-A5B2D1C8E901");
            Type t = Type.GetTypeFromCLSID(clsid, true);
            object obj = Activator.CreateInstance(t);

            var initFile = obj as IInitializeWithFile;
            if (initFile == null) {
                Console.WriteLine("Step 1: IInitializeWithFile NOT found!");
                return 1;
            }
            Console.WriteLine("Step 1: IInitializeWithFile found!");
            initFile.Initialize(@"C:\StarPlayer\test_sample.mp4", 0);
            Console.WriteLine("Step 2: Initialize called!");

            var prev = obj as IPreviewHandler;
            if (prev == null) {
                Console.WriteLine("Step 3: IPreviewHandler NOT found!");
                return 2;
            }
            Console.WriteLine("Step 3: IPreviewHandler found!");

            IntPtr hwnd = GetDesktopWindow();
            Console.WriteLine("Step 4: Desktop Window: " + hwnd);

            RECT rc = new RECT { left = 0, top = 0, right = 400, bottom = 300 };
            prev.SetWindow(hwnd, ref rc);
            Console.WriteLine("Step 5: SetWindow OK!");

            prev.DoPreview();
            Console.WriteLine("Step 6: DoPreview OK!");

            prev.Unload();
            Console.WriteLine("Step 7: Unload OK!");

            Marshal.ReleaseComObject(obj);
            Console.WriteLine("SUCCESS_ALL");
            return 0;
        } catch (Exception ex) {
            Console.WriteLine("Exception: " + ex.ToString());
            return 99;
        }
    }
}
