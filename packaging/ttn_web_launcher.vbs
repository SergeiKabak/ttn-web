' ttn_web_launcher.vbs
' Без аргументов: запускает ttn_web.exe скрыто (без окна консоли).
' install         : прописать автозагрузку в HKCU\...\Run
' remove          : удалить автозагрузку
Option Explicit

Dim sh, fso, dir, exe, cfg, logf, pidf, q, cmd, arg
Set sh = CreateObject("WScript.Shell")
Set fso = CreateObject("Scripting.FileSystemObject")

dir = fso.GetParentFolderName(WScript.ScriptFullName)
q = Chr(34)

If WScript.Arguments.Count > 0 Then
    arg = LCase(WScript.Arguments(0))
    If arg = "install" Then
        sh.RegWrite "HKCU\Software\Microsoft\Windows\CurrentVersion\Run\ttn-web", _
                    "wscript.exe //B " & q & WScript.ScriptFullName & q, "REG_SZ"
        WScript.Echo "Autostart enabled for current user."
        WScript.Quit 0
    ElseIf arg = "remove" Then
        On Error Resume Next
        sh.RegDelete "HKCU\Software\Microsoft\Windows\CurrentVersion\Run\ttn-web"
        On Error GoTo 0
        WScript.Echo "Autostart disabled."
        WScript.Quit 0
    End If
End If

exe  = dir & "\ttn_web.exe"
cfg  = dir & "\settings.ini"
logf = dir & "\ttn_web.log"
pidf = dir & "\ttn_web.pid"

If Not fso.FileExists(exe) Then
    WScript.Echo "ttn_web.exe not found: " & exe
    WScript.Quit 1
End If

sh.CurrentDirectory = dir
cmd = q & exe & q & " --port 8080 --host 127.0.0.1" & _
      " --config " & q & cfg & q & _
      " --log " & q & logf & q & _
      " --pid-file " & q & pidf & q
sh.Run cmd, 0, False
