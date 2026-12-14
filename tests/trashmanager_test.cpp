#include "trashmanager.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <stdexcept>
#ifdef Q_OS_WIN
#define NOMINMAX
#include <windows.h>
#endif
static void check(bool b,const char* s){if(!b)throw std::runtime_error(s);}
int main(int argc,char** argv){
    QCoreApplication app(argc,argv);QTemporaryDir root;check(root.isValid(),"temporary root");
    QDir dir(root.path());check(dir.mkdir("slides_fixture"),"slides dir");
    const auto source=dir.filePath("slides_fixture/slide_fixture_001.jpg");
    QFile f(source);check(f.open(QIODevice::WriteOnly)&&f.write("fixture",7)==7,"fixture write");f.close();
    check(TrashManager::moveToApplicationTrash(source,root.path(),"manual","manual","test"),"application trash");
    const auto name=TrashManager::encodeTrashFilename(source,"manual");
    const auto trashed=QDir(TrashManager::getTrashDirectory(root.path())).filePath(name);
    check(QFile::exists(trashed)&&TrashManager::getTrashCount(root.path())==1,"trash entry");
#ifdef Q_OS_WIN
    HANDLE lock=CreateFileW(reinterpret_cast<LPCWSTR>(trashed.utf16()),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    check(lock!=INVALID_HANDLE_VALUE,"lock file");
    int count=TrashManager::emptyApplicationTrash(root.path(),true);
    CloseHandle(lock);
    check(count==0&&QFile::exists(trashed)&&TrashManager::getTrashCount(root.path())==1,"failed system recycle must preserve file/record");
#endif
    // Also cover a missing file: a failed action must retain its record.
    const auto parked=dir.filePath("parked.jpg");check(QFile::rename(trashed,parked),"park");
    check(TrashManager::emptyApplicationTrash(root.path(),true)==0&&TrashManager::getTrashCount(root.path())==1,"missing file record retained");
    check(QFile::rename(parked,trashed),"restore parked");
    check(dir.rmdir("slides_fixture"), "simulate externally removed folder");
    check(!TrashManager::restoreFromApplicationTrash(name,root.path()), "restore without folder must fail");
    check(QFile::exists(trashed) && TrashManager::getTrashCount(root.path()) == 1, "failed restore preserves trash");
    check(dir.mkdir("slides_fixture"), "return original folder");
    const auto unknown = QDir(TrashManager::getTrashDirectory(root.path())).filePath("unknown.jpg");
    check(QFile::copy(trashed,unknown), "create unknown file");
    check(!TrashManager::restoreFromApplicationTrash("unknown.jpg",root.path()) && QFile::exists(unknown),
          "unknown trash file must not move to system recycle bin");
    check(TrashManager::restoreFromApplicationTrash(name,root.path()),"restore");
    QFile restored(source);check(restored.open(QIODevice::ReadOnly)&&restored.readAll()=="fixture","restored bytes");
}
