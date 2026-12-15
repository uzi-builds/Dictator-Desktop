// Run from the project root after a build, with no external model calls.
const assert=require('node:assert/strict'),http=require('node:http'),path=require('node:path');
const fs=require('node:fs'),cp=require('node:child_process');
const root=fs.mkdtempSync(path.join(require('os').tmpdir(),'Dictator-Wake-'));
fs.copyFileSync('dist/WebView2Loader.dll',path.join(root,'WebView2Loader.dll'));
const vs=cp.execFileSync(path.join(process.env['ProgramFiles(x86)'],'Microsoft Visual Studio/Installer/vswhere.exe'),
 ['-latest','-products','*','-requires','Microsoft.VisualStudio.Component.VC.Tools.x86.x64','-property','installationPath'],{encoding:'utf8'}).trim();
const bat=path.join(root,'build.cmd');
fs.writeFileSync(bat,['@echo off','call "'+vs+'\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul','if errorlevel 1 exit /b 1',
 'cl /nologo /utf-8 /O1 /EHsc /std:c++17 /DUNICODE /D_UNICODE /I"deps\\webview2\\build\\native\\include" tests\\view-recovery-tests.cpp dist\\resource.res /Fo"'+root+'\\test.obj" /Fe:"'+root+'\\test.exe" /link /SUBSYSTEM:CONSOLE ws2_32.lib winhttp.lib comdlg32.lib shell32.lib ole32.lib user32.lib gdi32.lib advapi32.lib crypt32.lib',
 'exit /b %errorlevel%'].join('\r\n'));
cp.execFileSync(process.env.ComSpec,['/d','/c',bat],{stdio:'inherit'});
cp.execFileSync(path.join(root,'test.exe'),[],{cwd:root,windowsHide:true,stdio:'inherit',timeout:85000});
