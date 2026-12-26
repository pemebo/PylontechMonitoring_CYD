#pragma once
#include <Arduino.h>

const char FILEMANAGER_PAGE[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html>
<head>
<meta charset="UTF-8">
<title>File Manager</title>
<style>
body { font-family: sans-serif; padding: 20px; }
table { border-collapse: collapse; width: 100%; margin-top: 20px; }
td, th { border: 1px solid #ccc; padding: 6px; }
button { padding: 6px 12px; margin-left: 10px; }
</style>
</head>
<body>

<h2>ESP32 File Manager</h2>

<!-- Breadcrumb navigation -->
<div id="breadcrumb"></div>

<input type="file" id="file" multiple>
<button onclick="upload()">Upload</button>

<progress id="prog" value="0" max="100" style="display:none"></progress>
<span id="progtext"></span>

<table id="tbl"></table>

<script>
function parsePath(path) {
    if (path === "/") return [];
    return path.split('/').filter(p => p !== '');
}

function getUrlParam(name) {
    const params = new URLSearchParams(window.location.search);
    return params.get(name);
}

function load() {
    let currentPath = getUrlParam("path") || "/";

    fetch('/fm/list?path=' + encodeURIComponent(currentPath))
    .then(r => r.json())
    .then(list => {
        // File names are data: build the nodes, never an HTML string.
        let bread = [link("/", pageUrl("/"))];
        let path = "";
        parsePath(currentPath).forEach(part => {
            path += "/" + part;
            bread.push(" ", link(part + "/", pageUrl(path)));
        });
        document.getElementById("breadcrumb").replaceChildren(...bread);

        let head = document.createElement("tr");
        ["Name", "Size", "Action"].forEach(text => {
            let th = document.createElement("th");
            th.textContent = text;
            head.append(th);
        });
        document.getElementById("tbl").replaceChildren(head, ...list.map(f => fileRow(currentPath, f)));
    });
}

function pageUrl(path) {
    return "/filemanager?path=" + encodeURIComponent(path);
}

function link(text, href) {
    let a = document.createElement("a");
    a.href = href;
    a.textContent = text;
    return a;
}

function fileRow(currentPath, f) {
    let fullPath = (currentPath === "/" ? "/" : currentPath + "/") + f.name;

    let row = document.createElement("tr");
    row.insertCell().append(f.type === "dir" ? link("/" + f.name, pageUrl(fullPath)) : f.name);
    row.insertCell().textContent = f.size + " bytes";

    let actions = row.insertCell();
    if (f.type === "file")
        actions.append(link("Download", "/fm/download?file=" + encodeURIComponent(fullPath)), " ");

    let remove = link("Delete", "#");
    remove.addEventListener("click", e => {
        e.preventDefault();
        del(fullPath);
    });
    actions.append(remove);
    return row;
}

async function upload() {
    let files = document.getElementById("file").files;
    if (!files.length) return;

    let prog = document.getElementById("prog");
    let progtext = document.getElementById("progtext");

    prog.style.display = "inline-block";
    prog.value = 0;
    progtext.innerText = "0%";

    for (let i = 0; i < files.length; i++) {
        let f = files[i];

        let fd = new FormData();
        fd.append("file", f, f.name);

        await new Promise((resolve, reject) => {
            let xhr = new XMLHttpRequest();
            xhr.open("POST", "/fm/upload");

            xhr.upload.onprogress = function(e) {
                if (e.lengthComputable) {
                    let p = Math.round((e.loaded / e.total) * 100);
                    prog.value = p;
                    progtext.innerText = `File ${i+1}/${files.length}: ${p}%`;
                }
            };

            xhr.onload = function() {
                if (xhr.status === 200) resolve();
                else reject();
            };

            xhr.onerror = reject;
            xhr.send(fd);
        });
    }

    prog.value = 100;
    progtext.innerText = "Done!";
    load();
}

function del(name) {
    fetch("/fm/delete?file=" + encodeURIComponent(name), { method: "POST" })
    .then(() => load());
}

load();
</script>

</body>
</html>
)rawliteral";
