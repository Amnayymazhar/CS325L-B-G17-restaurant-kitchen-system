const input=document.getElementById('search');
if(input){input.addEventListener('input',()=>{const q=input.value.toLowerCase();document.querySelectorAll('#nav a').forEach(a=>a.classList.toggle('hidden',q&&!a.textContent.toLowerCase().includes(q)&&!a.getAttribute('href').includes(q)));});}
