Test

## Win32 GUI client

The client now starts as a native Windows desktop window rather than relying on the Windows Terminal or a classic console host. The existing menu/game text layout is rendered into a Win32 window, and the SMALL / NORMAL / LARGE setting changes the actual window dimensions and font size. Keyboard navigation remains arrow keys / Enter / Esc; multiplayer server communication remains in the existing Winsock client.

Open `Client/Client.sln` in Visual Studio 2022 and build the `Client` project (x64, Debug or Release). The server remains a separate console project under `Server/Server.sln`.
