#pragma once
/* 路徑只由原生選檔器與檔案總管提供。網頁只能要求目前檔案的頁次、驗證、編輯或解壓縮。 */
static bool archive_path(const char *path) {
  return path && *path=='/' && strnlen(path,PATH_MAX)<PATH_MAX;
}
static void archive_list_path(const char *path,void *unused) {
  (void)unused;
  if (ds->doc.operation!=PICK_ARCHIVE) return;
  if (!archive_path(path) || screen_guard_active() || power_waiting()) { reply("E\tinvalid"); return; }
  strcpy(ds->doc.target,path);
  char *args[]={"agenticos","--files","archive-list-json",ds->doc.target,NULL};
  launch_document_job(ARCHIVE_OPEN,args);
}
static void archive_pack_folder(const char *path,void *unused) {
  (void)unused;
  if (ds->doc.operation!=PICK_PACK) return;
  if (!archive_path(path) || screen_guard_active() || power_waiting()) { reply("E\tinvalid"); return; }
  char *args[]={"agenticos","--files","zip",(char *)path,NULL};
  launch_document_job(ARCHIVE_PACK,args);
}
static void archive_pack_files(const char *dir,const char *const *names,size_t count,void *context) {
  if (ds->doc.operation!=PICK_PACK) return;
  if (!archive_path(dir) || !count || count>FILE_PICKER_CHOICE_LIMIT || screen_guard_active() || power_waiting()) {
    reply("E\tinvalid"); return;
  }
  bool add=context==ds, volumes=context==ds->doc.archive_index;
  size_t start=add?5:volumes?4:3;
  char *args[FILE_PICKER_CHOICE_LIMIT+6]={"agenticos","--files",add?"archive-add":volumes?"zip-volumes":"zip"};
  if (volumes) args[3]=ds->doc.archive_index;
  if (add) { args[3]=ds->doc.path; args[4]=ds->doc.version; }
  bool valid=true;
  for (size_t i=0;i<count;i++) {
    const char *name=names[i];
    if (!*name || strchr(name,'/') || !strcmp(name,".") || !strcmp(name,"..") ||
        asprintf(&args[start+i],"%s%s%s",dir,!strcmp(dir,"/")?"":"/",name)<0) {
      args[start+i]=NULL; valid=false; break;
    }
  }
  if (valid) launch_document_job(add?ARCHIVE_EDIT:ARCHIVE_PACK,args);
  else reply("E\tinvalid");
  for (size_t i=0;i<count;i++) free(args[start+i]);
}
static void archive_destination(const char *path,void *unused) {
  (void)unused;
  if (ds->doc.operation!=PICK_EXTRACT) return;
  if (!archive_path(path) || screen_guard_active() || power_waiting()) { reply("E\tinvalid"); return; }
  char *args[]={"agenticos","--files","archive-extract-to",ds->doc.path,ds->doc.version,
                ds->doc.archive_index,(char *)path,NULL};
  launch_document_job(ARCHIVE_EXTRACT,args);
}
bool app_document_archive_drop(unsigned slot,const char *const *paths,size_t count,bool commit) {
  if (slot>=CONTENT_LIMIT || documents[slot].doc.operation!=IDLE) return false;
  struct DocumentState *state=&documents[slot];
  return archive_drop_prepare(&state->drop,state->doc.path,paths,count,commit);
}
void app_document_archive_request(unsigned id,const char *request,const char *path) {
  if (app_document_busy() || screen_guard_active() || power_waiting()) {
    webview_editor_reply(id,"E\tunavailable"); return;
  }
  enum WinId owner=content_window((unsigned)(ds-documents));
  ds->doc.request=id;
  if (path && !*path && ds->drop.count) {
    char summary[32+FILE_PICKER_CHOICE_LIMIT*(NAME_MAX+1)];
    archive_drop_describe(&ds->drop,summary,sizeof summary);
    reply(summary);
    return;
  }
  if (!path && !strncmp(request,"drop ",5)) {
    const char *end=strchr(request,'\n');
    if (!archive_drop_matches(&ds->drop,request,end) || !valid_version(end+1)) {
      reply("E\tinvalid"); return;
    }
    char *args[FILE_PICKER_CHOICE_LIMIT+6]={"agenticos","--files","archive-add",ds->doc.path,(char *)(end+1)};
    for (unsigned i=0;i<ds->drop.count;i++) args[5+i]=ds->drop.paths[i];
    launch_document_job(ARCHIVE_EDIT,args);
    archive_drop_clear(&ds->drop);
    return;
  }
  archive_drop_clear(&ds->drop);
  if (!strcmp(request,"discard-drop")) { reply("C"); return; }
  if (path || !strcmp(request,"open")) {
    ds->doc.operation=PICK_ARCHIVE;
    if (path) archive_list_path(path,NULL);
    else file_picker_open(owner,".","zip,tar,gz,tgz,zst,tzst,7z,xz,txz,bz2,tbz,tbz2",archive_list_path,NULL);
    return;
  }
  if (!strncmp(request,"volumes ",8)) {
    const char *size=request+8;
    size_t len=strlen(size);
    if (!len || len>10 || size[0]=='0' || strspn(size,"0123456789")!=len ||
        strtoull(size,NULL,10)>UINT32_MAX) { reply("E\tinvalid"); return; }
    strcpy(ds->doc.archive_index,size);
    ds->doc.operation=PICK_PACK;
    file_picker_open_many(owner,".","*",FILE_PICKER_CHOICE_LIMIT,archive_pack_files,ds->doc.archive_index);
    return;
  }
  if (!strcmp(request,"pack") || !strcmp(request,"folder")) {
    ds->doc.operation=PICK_PACK;
    if (*request=='p') file_picker_open_many(owner,".","*",FILE_PICKER_CHOICE_LIMIT,archive_pack_files,NULL);
    else file_picker_open(owner,".",NULL,archive_pack_folder,NULL);
    return;
  }
  if (!*ds->doc.path) { reply("E\tinvalid"); return; }
  if (!strcmp(request,"verify")) {
    char *args[]={"agenticos","--files","archive-test",ds->doc.path,NULL};
    launch_document_job(ARCHIVE_VERIFY,args);
    return;
  }
  const char *index=strchr(request,'\n');
  if (index && !strncmp(request,"search ",7)) {
    const char *query=strchr(index+1,'\n');
    size_t digits=(size_t)(index-(request+7));
    char version[sizeof ds->doc.version];
    if (!digits || digits>=sizeof ds->doc.archive_index || strspn(request+7,"0123456789")!=digits ||
        !query || !query[1] || strlen(query+1)>1024 || (size_t)(query-index-1)>=sizeof version) {
      reply("E\tinvalid"); return;
    }
    memcpy(version,index+1,(size_t)(query-index-1));
    version[query-index-1]=0;
    if (!valid_version(version)) { reply("E\tinvalid"); return; }
    memcpy(ds->doc.archive_index,request+7,digits);
    ds->doc.archive_index[digits]=0;
    char *args[]={"agenticos","--files","archive-search-json",ds->doc.path,(char *)(query+1),
                  ds->doc.archive_index,version,NULL};
    launch_document_job(ARCHIVE_PAGE,args);
    return;
  }
  if (!index || !valid_version(index+1)) { reply("E\tinvalid"); return; }
  if (!strncmp(request,"add\n",4)) {
    strcpy(ds->doc.version,index+1);
    ds->doc.operation=PICK_PACK;
    file_picker_open_many(owner,".","*",FILE_PICKER_CHOICE_LIMIT,archive_pack_files,ds);
    return;
  }
  bool preview=!strncmp(request,"preview ",8), removing=!strncmp(request,"remove ",7);
  bool page=!strncmp(request,"page ",5), extract=!strncmp(request,"extract ",8);
  if (!page && !extract && !removing && !preview) { reply("E\tinvalid"); return; }
  const char *value=request+(page?5:removing?7:8);
  size_t len=(size_t)(index-value);
  if (!len || len>=sizeof ds->doc.archive_index ||
      (strspn(value,(extract||removing)?"0123456789,":"0123456789")!=len && !(extract && len==3 && !memcmp(value,"all",3)))) {
    reply("E\tinvalid"); return;
  }
  memcpy(ds->doc.archive_index,value,len);
  ds->doc.archive_index[len]=0;
  strcpy(ds->doc.version,index+1);
  if (preview) {
    char *args[]={"agenticos","--files","archive-preview",ds->doc.path,ds->doc.archive_index,ds->doc.version,NULL};
    launch_document_job(ARCHIVE_PAGE,args);
  } else if (removing) {
    char *args[]={"agenticos","--files","archive-remove",ds->doc.path,ds->doc.version,ds->doc.archive_index,NULL};
    launch_document_job(ARCHIVE_EDIT,args);
  } else if (page) {
    char *args[]={"agenticos","--files","archive-list-json",ds->doc.path,ds->doc.archive_index,ds->doc.version,NULL};
    launch_document_job(ARCHIVE_PAGE,args);
  } else {
    ds->doc.operation=PICK_EXTRACT;
    file_picker_open(owner,".",NULL,archive_destination,NULL);
  }
}
