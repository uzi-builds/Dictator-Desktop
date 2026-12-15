/* Local document extraction. Files never leave the device. */
window.DictatorFiles = (() => {
  const MAX_FILE = 32 * 1024 * 1024;
  const MAX_TEXT = 500000;
  const MAX_ZIP_TEXT = 128 * 1024 * 1024;
  const decode = bytes => new TextDecoder('utf-8', { fatal: false }).decode(bytes).replace(/^\uFEFF/, '');
  function zipEntries(buffer) {
    const bytes = new Uint8Array(buffer), view = new DataView(buffer);
    if (bytes.length < 22) throw new Error('ZIP повреждён');
    let end = -1;
    for (let i=bytes.length-22; i>=Math.max(0,bytes.length-65557); i--) {
      if (view.getUint32(i,true)===0x06054b50 && i+22+view.getUint16(i+20,true)===bytes.length) { end=i; break; }
    }
    if (end<0 || view.getUint16(end+4,true) || view.getUint16(end+6,true)) throw new Error('ZIP: повреждённый или многотомный архив');
    const count=view.getUint16(end+10,true); let offset=view.getUint32(end+16,true);
    if (count===65535 || offset===0xffffffff) throw new Error('ZIP64 не поддерживается. Выберите JSON из архива.');
    const entries=[]; let total=0;
    for (let i=0;i<count;i++) {
      if (offset+46>bytes.length || view.getUint32(offset,true)!==0x02014b50) throw new Error('ZIP: повреждён каталог');
      const flags=view.getUint16(offset+8,true), method=view.getUint16(offset+10,true);
      const compSize=view.getUint32(offset+20,true), uncompSize=view.getUint32(offset+24,true);
      const nameLen=view.getUint16(offset+28,true), extraLen=view.getUint16(offset+30,true), commentLen=view.getUint16(offset+32,true);
      const local=view.getUint32(offset+42,true);
      if (offset+46+nameLen+extraLen+commentLen>bytes.length || local+30>bytes.length || view.getUint32(local,true)!==0x04034b50) throw new Error('ZIP: неверные границы записи');
      const name=decode(bytes.subarray(offset+46,offset+46+nameLen));
      const dataStart=local+30+view.getUint16(local+26,true)+view.getUint16(local+28,true);
      if (dataStart+compSize>bytes.length) throw new Error('ZIP: неполные данные');
      if (/\.(json|xml|rels)$/i.test(name)) {
        total+=uncompSize;
        if (uncompSize>MAX_ZIP_TEXT || total>256*1024*1024) throw new Error('ZIP: слишком много распакованных данных');
      }
      entries.push({name,flags,method,compSize,uncompSize,dataStart,crc:view.getUint32(offset+16,true)});
      offset+=46+nameLen+extraLen+commentLen;
    }
    return entries;
  }
  const crcTable=Uint32Array.from({length:256},(_,n)=>{let c=n;for(let i=0;i<8;i++)c=(c>>>1)^((c&1)?0xedb88320:0);return c>>>0});
  function crc32(bytes) {
    let crc=0xffffffff;
    for (const byte of bytes) crc=(crc>>>8)^crcTable[(crc^byte)&255];
    return (crc^0xffffffff)>>>0;
  }
  async function zipText(buffer,entry) {
    if (entry.flags&1) throw new Error('ZIP защищён паролем');
    if (entry.uncompSize>MAX_ZIP_TEXT) throw new Error('ZIP: запись превышает 128 МБ');
    const bytes=new Uint8Array(buffer,entry.dataStart,entry.compSize);
    let out;
    if(entry.method===0) out=bytes;
    else if(entry.method===8) {
      // Supplying the bounded output buffer prevents forged ZIP sizes from allocating unbounded memory.
      out=fflate.inflateSync(bytes,{out:new Uint8Array(entry.uncompSize)});
    } else throw new Error('ZIP: неизвестное сжатие '+entry.method);
    if(out.length!==entry.uncompSize || crc32(out)!==entry.crc) throw new Error('ZIP: нарушена целостность '+entry.name);
    return decode(out);
  }
  let pdfModule;
  async function readText(file) {
    if(file.size>MAX_FILE) throw new Error('Файл превышает 32 МБ');
    const ext=file.name.split('.').pop().toLowerCase(); let text='';
    if(ext==='pdf') {
      pdfModule ||= import('/assets/pdf.min.mjs');
      const pdfjs=await pdfModule;
      pdfjs.GlobalWorkerOptions.workerSrc='/assets/pdf.worker.min.mjs';
      const task=pdfjs.getDocument({data:new Uint8Array(await file.arrayBuffer()),isEvalSupported:false,useSystemFonts:true});
      const pdf=await task.promise;
      try {
        const pages=[]; let length=0;
        for(let i=1;i<=pdf.numPages;i++) {
          const page=await pdf.getPage(i), content=await page.getTextContent();
          const line=content.items.map(item => item.str+(item.hasEOL?'\n':' ')).join('');
          length+=line.length; if(length>MAX_TEXT) throw new Error('Документ превышает 500 000 символов. Разделите его.');
          pages.push(line); page.cleanup();
        }
        text=pages.join('\n\n');
      } finally { await task.destroy(); }
    } else if(ext==='docx'||ext==='odt') {
      const buffer=await file.arrayBuffer(), entries=zipEntries(buffer);
      const entry=entries.find(e=>e.name===(ext==='docx'?'word/document.xml':'content.xml'));
      if(!entry) throw new Error('Не найден текст документа');
      const xml=new DOMParser().parseFromString(await zipText(buffer,entry),'application/xml');
      if(xml.querySelector('parsererror')) throw new Error('Документ содержит повреждённый XML');
      // In Office XML, a line break or tab is an empty element, not a text node.
      const odt=ext==='odt';
      for(const token of xml.querySelectorAll(odt?'tab,line-break,s':'tab,br,cr')){
        const separator=token.localName==='tab'?'\t':token.localName==='s'?' ':'\n';
        token.replaceWith(xml.createTextNode(separator));
      }
      const paragraphs=Array.from(xml.querySelectorAll(odt?'p,h':'p'));
      text=paragraphs.map(p=>p.textContent).join('\n');
    } else if(ext==='rtf') {
      const rtf=await file.text();
      text=rtf.replace(/\\u(-?\d+)\??/g,(_,n)=>String.fromCharCode((Number(n)+65536)%65536))
        .replace(/\\'([0-9a-f]{2})/gi,(_,h)=>new TextDecoder('windows-1251').decode(Uint8Array.of(parseInt(h,16))))
        .replace(/\\(?:par|line)\b\s?/g,'\n').replace(/\\[a-z]+-?\d*\s?/gi,'').replace(/[{}]/g,'');
    } else {
      if(!/^(txt|md|json|jsonc|js|ts|tsx|jsx|py|cpp|c|h|hpp|cs|html|css|yaml|yml|xml|csv|tsv|log|sql|sh|ps1)$/.test(ext)) throw new Error('Выберите PDF, DOCX, ODT, RTF или текстовый файл');
      text=await file.text();
      if(text.includes('\0')) throw new Error('Файл содержит двоичные данные');
    }
    text=text.replace(/\r\n/g,'\n').trim();
    if(text.length>MAX_TEXT) throw new Error('Документ превышает 500 000 символов. Разделите его.');
    return text;
  }
  return {readText,zipEntries,zipText};
})();
