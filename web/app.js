// 基础预订使用 details + 原生表单。支持 dialog 时才把同一张表单移入弹窗。
const books = document.querySelectorAll('.book');
if (books.length && typeof HTMLDialogElement !== 'undefined' && HTMLDialogElement.prototype.showModal) {
  const dialog = document.createElement('dialog');
  const close = document.createElement('button');
  close.type = 'button';
  close.className = 'close';
  close.textContent = '×';
  close.setAttribute('aria-label', '关闭');
  dialog.append(close);
  document.body.append(dialog);
  close.addEventListener('click', () => dialog.close());
  dialog.addEventListener('click', event => {
    if (event.target !== dialog) return;
    const box = dialog.getBoundingClientRect();
    if (event.clientX < box.left || event.clientX > box.right || event.clientY < box.top || event.clientY > box.bottom) dialog.close();
  });

  function openBooking(book) {
    const form = book.querySelector('form');
    dialog.setAttribute('aria-label', form.querySelector('h2').textContent);
    dialog.append(form);
    dialog.addEventListener('close', () => book.append(form), { once: true });
    dialog.showModal();
    form.elements.qty.focus();
  }
  for (const book of books) {
    const trigger = book.querySelector('summary');
    trigger.setAttribute('aria-haspopup', 'dialog');
    trigger.addEventListener('click', event => {
      event.preventDefault();
      openBooking(book);
    });
  }
  // 从商品卡登录回来后继续原来的选择，刷新不重复弹窗。
  const url = new URL(location.href);
  const selected = document.getElementById(`product-${url.searchParams.get('product')}`);
  const book = selected?.querySelector('.book');
  if (book) {
    url.searchParams.delete('product');
    history.replaceState(null, '', url);
    openBooking(book);
  }
}

// WebView 不一定提供系统 confirm。只在支持网页弹窗的浏览器中增强二次确认。
if (typeof HTMLDialogElement !== 'undefined' && HTMLDialogElement.prototype.showModal && HTMLFormElement.prototype.requestSubmit) {
  for (const form of document.querySelectorAll('form[data-confirm]')) {
    let approved = false;
    form.addEventListener('submit', event => {
      if (approved) return;
      event.preventDefault();
      const dialog = document.createElement('dialog');
      const question = document.createElement('h2');
      const cancel = document.createElement('button');
      const confirm = document.createElement('button');
      const actions = document.createElement('div');
      question.textContent = form.dataset.confirm;
      dialog.setAttribute('aria-label', question.textContent);
      actions.className = 'row confirm-actions';
      cancel.className = 'soft';
      cancel.textContent = '返回检查';
      confirm.textContent = '确认';
      cancel.onclick = () => dialog.close();
      confirm.onclick = () => {
        dialog.close();
        approved = true;
        form.requestSubmit(event.submitter || undefined); // 保留提交按钮携带的订单号
        approved = false;
      };
      dialog.addEventListener('close', () => dialog.remove(), { once: true });
      actions.append(cancel, confirm);
      dialog.append(question, actions);
      document.body.append(dialog);
      dialog.showModal();
    });
  }
}

const roles = document.querySelector('.roles');
if (roles) {
  const account = roles.form.elements.account;
  const update = () => {
    account.placeholder = roles.form.elements.as.value === 'staff' ? '员工工号' : '11 位顾客手机号';
  };
  roles.addEventListener('change', update);
  update();
}
