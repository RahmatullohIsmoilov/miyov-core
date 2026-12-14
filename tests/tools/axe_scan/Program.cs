// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The VexelUI Authors
//
// axe_scan <text_editor.exe> [output directory]
//
// Starts the editor, runs the Axe.Windows rules (the automated checks of
// Accessibility Insights for Windows FastPass) on its window and prints
// every error. Exit code 0 when there are none. The .a11ytest results file
// opens in Accessibility Insights for Windows for a closer look.

using System;
using System.Diagnostics;
using System.IO;
using System.Threading;
using Axe.Windows.Automation;
using Axe.Windows.Automation.Data;

internal static class Program
{
    private static string Property(ElementInfo? element, string key)
    {
        if (element?.Properties == null)
        {
            return "";
        }
        foreach (var kv in element.Properties)
        {
            if (kv.Key == key)
            {
                return kv.Value ?? "";
            }
        }
        return "";
    }

    private static int Main(string[] args)
    {
        if (args.Length < 1)
        {
            Console.WriteLine("usage: axe_scan <text_editor.exe> [output directory]");
            return 2;
        }
        string outDir = args.Length > 1 ? args[1] : Path.Combine(Path.GetTempPath(), "vexel-axe-scan");
        Directory.CreateDirectory(outDir);

        using Process? editor = Process.Start(new ProcessStartInfo(args[0], "--chrome win11") { UseShellExecute = false });
        if (editor == null)
        {
            Console.WriteLine($"FAIL  could not start {args[0]}");
            return 1;
        }
        try
        {
            // The editor is a console-subsystem program, so WaitForInputIdle
            // throws for it. Poll for its top-level window instead.
            for (int i = 0; i < 200 && editor.MainWindowHandle == IntPtr.Zero && !editor.HasExited; ++i)
            {
                Thread.Sleep(100);
                editor.Refresh();
            }
            if (editor.HasExited || editor.MainWindowHandle == IntPtr.Zero)
            {
                Console.WriteLine("FAIL  the editor window did not appear within 20 seconds");
                return 1;
            }
            Thread.Sleep(1000); // first paint and the accessibility tree

            Config config = Config.Builder.ForProcessId(editor.Id)
                .WithOutputFileFormat(OutputFileFormat.A11yTest)
                .WithOutputDirectory(outDir)
                .Build();
            IScanner scanner = ScannerFactory.CreateScanner(config);
            ScanOutput output = scanner.Scan(new ScanOptions("text_editor", null));

            int errors = 0;
            int windows = 0;
            foreach (WindowScanOutput window in output.WindowScanOutputs)
            {
                ++windows;
                errors += window.ErrorCount;
                foreach (ScanResult error in window.Errors)
                {
                    Console.WriteLine(
                        $"FAIL  {error.Rule?.ID}: {error.Rule?.Description} " +
                        $"(element \"{Property(error.Element, "Name")}\", {Property(error.Element, "ControlType")})");
                }
                if (!string.IsNullOrEmpty(window.OutputFile.A11yTest))
                {
                    Console.WriteLine($"NOTE  results: {window.OutputFile.A11yTest} (opens in Accessibility Insights for Windows)");
                }
            }
            Console.WriteLine(errors == 0
                ? $"PASS  axe-windows found no accessibility errors in {windows} window(s)"
                : $"{errors} accessibility error(s)");
            return errors == 0 && windows > 0 ? 0 : 1;
        }
        catch (Exception e)
        {
            Console.WriteLine($"FAIL  scan failed: {e.Message}");
            return 1;
        }
        finally
        {
            if (!editor.HasExited)
            {
                editor.Kill();
            }
        }
    }
}
