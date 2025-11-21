#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "buffer_mgr_stat.h"
#include "dberror.h"
#include "storage_mgr.h"
#include "btree_mgr.h"
#include "buffer_mgr.h"

//************************************Data Structures*************************************

//Data structure about page
typedef struct page_struct_data{
    int isLeaf;
    int numEntries;
    
    int parentPageNum;
    int currentPageNum;

    float *childPtrs; 
    int *nodeKeys; 
    
}page_struct_data;

//Meta data of the file
typedef struct file_Metadata{
    // Root page number of the B+ tree.
    int rootNodePage;
    int totalNodeCount; 
    // Number of entries (key-pointer pairs) per page.
    int totalKeyCount; 
    int dataKeyType; // optional value
    // Maximum number of entries allowed per page.
    int nodeCapacity;
    
}file_Metadata;

//Mgmt Data
typedef struct tree_DS{
    SM_FileHandle diskFile;
    file_Metadata fileMetaInfo;
    BM_PageHandle* pageAccessor;
    BM_BufferPool* memoryPool;
}tree_DS;

//Key Data, it has key and left and right pointer_to_pages
typedef struct data{
    float leftChildPtr;
    int keyValue;
    float rightChildPtr;
}data;

//Struct data typer for scanning data
typedef struct scan_tree_data{
    int *leafNodeList; //entry of leaf pages 
    int activeNodePage;//Page Number of current page
    int pageInMemory;
    page_struct_data currentNodeData;
    int nextLeafNodeIdx;
    int currentKeyPosition;
    // Total number of leaf pages in the B+ tree.
    int leafNodeCount;
}scan_tree_data;

//Global variables
static int leafCounter = 0;       
BT_ScanHandle* treeScanHandle;
scan_tree_data* scanContext;
BTreeHandle* treeAccessor;   
tree_DS* treeManager;

/************************************************Prototype of helper methods******************************************************/
int extractInt(char **ptr, char c);
RC loadMetaData(BM_BufferPool* bm, BM_PageHandle* ph, file_Metadata* fmd, int pageNumber);
float extractFloat(char **ptr, char c);
RC loadNodeData(BM_BufferPool* memPool, BM_PageHandle* pageHandle, page_struct_data* nodeInfo, int pageId);
page_struct_data findTargetLeaf(BM_BufferPool* memPool, BM_PageHandle* pageHandle, page_struct_data rootNode, int searchKey);
RC insertKeyToLeaf(page_struct_data* nodeData, int newKey, RID recordLoc);
RC allocateBuffer(char **buffer);
RC releaseBuffer(char **buffer);
RC serializeKeyPtrs(page_struct_data* nodeData, char* outputBuf);
RC serializeMetaInfo(file_Metadata* metaInfo, char* outputBuf);
RC serializeNodeData(page_struct_data* nodeData, char* outputBuf);
RC writeBufferData(BM_BufferPool* memPool, BM_PageHandle* pageHandle, char* content, int pageId);
// Updates parent node pointers to reflect changes in child nodes (like after a split)
RC propagateSplit(BTreeHandle *tree, int pageNumber, data keyInfo);
RC updateParentLinks(BTreeHandle* tree, page_struct_data node);
// Inserts a key and its corresponding pointer in a non-leaf page of the B+ tree
RC insertRouteKey(page_struct_data* page, data keyInfo);
// Deletes a key from a leaf page in the B+ tree.
RC removeKeyFromLeaf(page_struct_data* nodeData, int targetKey);
// Identifies the leaf pages of the B+ tree, starting from the root
RC collectLeafNodes(page_struct_data startNode, BM_BufferPool* memPool, BM_PageHandle* pageHandle, int* leafList);

//Initializing the index manager

extern RC initIndexManager(void *mgmtData){
    printf("Initializing Index Manager");
    return RC_OK;
}

extern RC shutdownIndexManager(){
    printf("Shutting down Index manager");
    printf("Shutdown Index Manager performed");
    return RC_OK;
}

//B-Tree index operations including create, edit, delete

//Create brtree
// Function to create a B-tree
RC createBtree(char *idxId, DataType keyType, int n) {
    // Allocate memory for B-tree management structures
    treeManager = malloc(sizeof(tree_DS));
    treeAccessor = malloc(sizeof(BTreeHandle));
    treeScanHandle = malloc(sizeof(BT_ScanHandle));
    scanContext = malloc(sizeof(scan_tree_data));
    
    if (!treeManager || !treeAccessor || !treeScanHandle || !scanContext) {
        return RC_WRITE_FAILED; // Memory allocation failure
    }
    
    // Initialize buffer pool and page handler
    treeManager->memoryPool = MAKE_POOL();
    treeManager->pageAccessor = MAKE_PAGE_HANDLE();
    
    // Link management structures
    treeAccessor->mgmtData = treeManager;
    treeScanHandle->mgmtData = scanContext;
    
    // Create underlying storage file
    RC status = createPageFile(idxId);
    if (status != RC_OK) {
        return status;
    }
    
    // Open the newly created file
    status = openPageFile(idxId, &(treeManager->diskFile));
    if (status != RC_OK) {
        return status;
    }
    
    // Set up initial B-tree metadata
    treeManager->fileMetaInfo.totalNodeCount = 1;  // Start with just root node
    treeManager->fileMetaInfo.rootNodePage = 1;    // Root is at page 1
    treeManager->fileMetaInfo.totalKeyCount = 0;   // No keys initially
    treeManager->fileMetaInfo.nodeCapacity = n;    // Max keys per node
    treeManager->fileMetaInfo.dataKeyType = keyType;  // Store key type
    
    // Initialize buffer pool with file
    initBufferPool(treeManager->memoryPool, idxId, 10, RS_FIFO, NULL);
    
    // Ensure file has enough space for metadata and root
    ensureCapacity(2, &(treeManager->diskFile));
    
    // Write metadata to page 0
    char *metaBuffer;
    allocateBuffer(&metaBuffer);
    serializeMetaInfo(&(treeManager->fileMetaInfo), metaBuffer);
    writeBufferData(treeManager->memoryPool, treeManager->pageAccessor, metaBuffer, 0);
    releaseBuffer(&metaBuffer);
    
    // Create initial root node (empty leaf)
    page_struct_data rootNode;
    rootNode.currentPageNum = 1;
    rootNode.isLeaf = 1;         // Root starts as leaf in empty tree
    rootNode.parentPageNum = -1; // Root has no parent
    rootNode.numEntries = 0;     // No entries yet
    
    // Write root node to disk
    char *nodeBuffer;
    allocateBuffer(&nodeBuffer);
    serializeNodeData(&rootNode, nodeBuffer);
    writeBufferData(treeManager->memoryPool, treeManager->pageAccessor, nodeBuffer, rootNode.currentPageNum);
    releaseBuffer(&nodeBuffer);
    
    // Flush and close buffer pool
    shutdownBufferPool(treeManager->memoryPool);
    
    return RC_OK;
}

// Function to open an existing B-tree
extern RC openBtree(BTreeHandle **tree, char *idxId) {
    // Open the specified file containing B-tree data
    RC fileOpenStatus = openPageFile(idxId, &(treeManager->diskFile));
    if (fileOpenStatus != RC_OK) {
        return fileOpenStatus;
    }
    
    // Create and initialize buffer pool resources
    treeManager->memoryPool = MAKE_POOL();
    treeManager->pageAccessor = MAKE_PAGE_HANDLE();
    
    // Configure buffer pool with appropriate settings
    initBufferPool(treeManager->memoryPool, idxId, 10, RS_FIFO, NULL);
    
    // Retrieve metadata from page 0 of the file
    file_Metadata storedMetaInfo;
    RC metadataStatus = loadMetaData(treeManager->memoryPool, 
                                   treeManager->pageAccessor, 
                                   &storedMetaInfo, 0);
                                    
    if (metadataStatus != RC_OK) {
        return metadataStatus;
    }
    
    // Update the tree manager with retrieved metadata
    treeManager->fileMetaInfo.rootNodePage = storedMetaInfo.rootNodePage;
    treeManager->fileMetaInfo.totalNodeCount = storedMetaInfo.totalNodeCount;
    treeManager->fileMetaInfo.totalKeyCount = storedMetaInfo.totalKeyCount;
    treeManager->fileMetaInfo.nodeCapacity = storedMetaInfo.nodeCapacity;
    treeManager->fileMetaInfo.dataKeyType = storedMetaInfo.dataKeyType;
    
    // Configure the tree handle with appropriate values
    treeAccessor->idxId = idxId;
    treeAccessor->keyType = storedMetaInfo.dataKeyType;
    treeAccessor->mgmtData = treeManager;
    
    // Return the initialized tree handle through the output parameter
    *tree = treeAccessor;
    
    return RC_OK;
}

// Function to close the B-tree
extern RC closeBtree(BTreeHandle *tree) {
    // Extract tree management data
    tree_DS *mgmtInfo = (tree_DS*)tree->mgmtData;
    
    // Persist metadata to disk before shutdown
    char *metaBuffer = NULL;
    allocateBuffer(&metaBuffer);
    
    // Format current metadata state into buffer
    serializeMetaInfo(&(mgmtInfo->fileMetaInfo), metaBuffer);
    
    // Write metadata to page 0
    writeBufferData(mgmtInfo->memoryPool, 
                  mgmtInfo->pageAccessor, 
                  metaBuffer, 
                  0);
    
    // Release temporary buffer memory
    releaseBuffer(&metaBuffer);
    
    // Ensure all pending changes are flushed
    forceFlushPool(mgmtInfo->memoryPool);
    
    // Release buffer pool resources
    shutdownBufferPool(mgmtInfo->memoryPool);
    
    // Free dynamically allocated resources
    free(mgmtInfo->memoryPool);
    free(mgmtInfo->pageAccessor);
    
    // Free management data structure
    free(tree->mgmtData);
    
    // Free tree handle itself
    free(tree);
    
    return RC_OK;
}

//Delete tree
extern RC deleteBtree(char *idxId){
    remove(idxId);
    return RC_OK;
}

//************************************Access information about a B-tree*******************

// Gets the number of nodes in the B-tree
RC getNumNodes(BTreeHandle *tree, int *result) {
    // Directly access the tree management data structure
    tree_DS *mgmtInfo = (tree_DS*)tree->mgmtData;
    
    // Set the result to the total node count from metadata
    *result = mgmtInfo->fileMetaInfo.totalNodeCount;
    
    return RC_OK;
}

// Get the key type used in the B-tree
RC getKeyType(BTreeHandle *tree, DataType *result) {
    *result = ((tree_DS*)tree->mgmtData)->fileMetaInfo.dataKeyType;
    return RC_OK;
}

// Get the number of entries in the B-tree
RC getNumEntries(BTreeHandle *tree, int *result) {
    *result = ((tree_DS*)tree->mgmtData)->fileMetaInfo.totalKeyCount;
    return RC_OK;
}

//***************************************Initializing the Helper functions****************************

int extractInt(char **ptr, char c) {
    char *tempCursor = *ptr;
    char *valueBuffer = (char*)malloc(100);
    memset(valueBuffer, '\0', 100);
    
    for (int i = 0; *tempCursor != c; i++, tempCursor++) {
        valueBuffer[i] = *tempCursor;
    }
    
    int parsedValue = atoi(valueBuffer);
    *ptr = tempCursor;
    free(valueBuffer);
    
    return parsedValue;
}

RC loadMetaData(BM_BufferPool* memPool, BM_PageHandle* pageHandle, file_Metadata* metaInfo, int pageId) {
    pinPage(memPool, pageHandle, pageId);
    
    char *cursor = pageHandle->data;
    cursor++;
    metaInfo->rootNodePage = extractInt(&cursor, '$');
    
    cursor++;
    metaInfo->totalNodeCount = extractInt(&cursor, '$');
    
    cursor++;
    metaInfo->totalKeyCount = extractInt(&cursor, '$');
    
    cursor++;
    metaInfo->nodeCapacity = extractInt(&cursor, '$');
    
    cursor++;
    metaInfo->dataKeyType = extractInt(&cursor, '$');
    
    unpinPage(memPool, pageHandle);
    
    return RC_OK;
}

float extractFloat(char **ptr, char c) {
    char *tempCursor = *ptr;
    char *valueBuffer = (char*)malloc(100);
    
    memset(valueBuffer, '\0', sizeof(valueBuffer));
    for (int i = 0; *tempCursor != c; tempCursor++, i++) {
        valueBuffer[i] = *tempCursor;
    }
    
    *ptr = tempCursor;
    float parsedValue = atof(valueBuffer);
    free(valueBuffer);
    
    return parsedValue;
}

RC loadNodeData(BM_BufferPool* memPool, BM_PageHandle* pageHandle, page_struct_data* nodeInfo, int pageId) {
    pinPage(memPool, pageHandle, pageId);
    
    char *pageData = pageHandle->data;
    pageData++;
    
    nodeInfo->isLeaf = extractInt(&pageData, '$');
    pageData++;
    
    nodeInfo->numEntries = extractInt(&pageData, '$');
    pageData++;
    
    nodeInfo->parentPageNum = extractInt(&pageData, '$');
    pageData++;
    
    nodeInfo->currentPageNum = extractInt(&pageData, '$');
    pageData++;
    
    int itemCounter = 0;
    float *childPointers = malloc((nodeInfo->numEntries+1) * sizeof(float));
    int *keyValues = malloc(nodeInfo->numEntries * sizeof(int));
    
    if(nodeInfo->numEntries > 0) {
        while(itemCounter < nodeInfo->numEntries) {
            childPointers[itemCounter] = extractFloat(&pageData, '$');
            pageData++;
            keyValues[itemCounter] = extractInt(&pageData, '$');
            pageData++;
            itemCounter++;
        }
        childPointers[itemCounter] = extractFloat(&pageData, '$');
    }
    
    nodeInfo->childPtrs = childPointers;
    nodeInfo->nodeKeys = keyValues;
    unpinPage(memPool, pageHandle);
    
    return RC_OK;
}

page_struct_data findTargetLeaf(BM_BufferPool* memPool, BM_PageHandle* pageHandle, page_struct_data rootNode, int searchKey) {
    if(rootNode.isLeaf) {
        return rootNode;
    }
    else {
        if(searchKey < rootNode.nodeKeys[0]) {
            int childPageId = round(rootNode.childPtrs[0]*10)/10;
            page_struct_data childNode;
            loadNodeData(memPool, pageHandle, &childNode, childPageId);
            return findTargetLeaf(memPool, pageHandle, childNode, searchKey);
        }
        else {
            int foundTargetChild = 0;
            size_t keyPos;
            for(keyPos = 0; keyPos < rootNode.numEntries-1; keyPos++) {
                if(searchKey >= rootNode.nodeKeys[keyPos] && searchKey < rootNode.nodeKeys[keyPos+1]) {
                    page_struct_data childNode;
                    foundTargetChild = 1;
                    int childPageId = round(rootNode.childPtrs[keyPos+1]*10)/10;
                    loadNodeData(memPool, pageHandle, &childNode, childPageId);
                    return findTargetLeaf(memPool, pageHandle, childNode, searchKey);
                }
            }
            if(!foundTargetChild) {
                int childPageId = round(rootNode.childPtrs[rootNode.numEntries]*10)/10;
                page_struct_data childNode;
                loadNodeData(memPool, pageHandle, &childNode, childPageId);
                return findTargetLeaf(memPool, pageHandle, childNode, searchKey);
            }
        }
    }
}

RC insertKeyToLeaf(page_struct_data* nodeData, int newKey, RID recordLoc) {
    float *newChildPtrs = (float*)malloc(sizeof(int)*10);
    int *newKeyValues = (int*)malloc(sizeof(int)*10);
    
    int posIdx = 0;
    while(posIdx < nodeData->numEntries && newKey > nodeData->nodeKeys[posIdx]) {
        newKeyValues[posIdx] = nodeData->nodeKeys[posIdx];
        newChildPtrs[posIdx] = nodeData->childPtrs[posIdx];
        posIdx++;
    }

    if(posIdx < nodeData->numEntries && newKey == nodeData->nodeKeys[posIdx]) {
        return RC_IM_KEY_ALREADY_EXISTS;
    }
    else {
        float recordPtr = recordLoc.page + recordLoc.slot*0.1;
        newKeyValues[posIdx] = newKey;
        newChildPtrs[posIdx] = recordPtr;
        posIdx++;
    }

    while(posIdx < nodeData->numEntries+1) {
        newChildPtrs[posIdx] = nodeData->childPtrs[posIdx-1];
        newKeyValues[posIdx] = nodeData->nodeKeys[posIdx-1];
        posIdx++;
    }

    newChildPtrs[posIdx] = -1;
    free(nodeData->nodeKeys);
    free(nodeData->childPtrs);
    nodeData->nodeKeys = newKeyValues;
    nodeData->childPtrs = newChildPtrs;
    nodeData->numEntries++;
    return RC_OK;
}

RC allocateBuffer(char **buffer) {
    *buffer = (char*)malloc(50*sizeof(char));
    memset(*buffer, '\0', 50);
    return RC_OK;
}

RC releaseBuffer(char **buffer){
    free(*buffer);
    return RC_OK;
}

RC serializeKeyPtrs(page_struct_data* nodeData, char* outputBuf) {
    char *cursor = outputBuf;
    int idx = 0;
    
    while(idx < nodeData->numEntries) {
        int ptrValue = round(nodeData->childPtrs[idx]*10);
        int slotNum = ptrValue % 10;
        int pageNum = ptrValue / 10;

        sprintf(cursor, "%d.%d$", pageNum, slotNum);
        cursor += 4;
        sprintf(cursor, "%d$", nodeData->nodeKeys[idx]);
        if(nodeData->nodeKeys[idx] >= 10) {
            cursor += 3;
        }
        else {
            cursor += 2;
        }
        idx++;
    }
    sprintf(cursor, "%0.1f$", nodeData->childPtrs[idx]);
    
    return RC_OK;
}

RC serializeMetaInfo(file_Metadata* metaInfo, char* outputBuf){
    //Create metadata for this index tree
    sprintf(outputBuf, "$%d$%d$%d$%d$%d$", 
            metaInfo->rootNodePage,
            metaInfo->totalNodeCount,
            metaInfo->totalKeyCount,
            metaInfo->nodeCapacity,
            metaInfo->dataKeyType);
    return RC_OK;
}

RC serializeNodeData(page_struct_data* nodeData, char* outputBuf) {
    sprintf(outputBuf, "$%d$%d$%d$%d$", 
            nodeData->isLeaf, 
            nodeData->numEntries, 
            nodeData->parentPageNum, 
            nodeData->currentPageNum);
    
    if(nodeData->numEntries > 0) {
        char* keyPtrData;
        allocateBuffer(&keyPtrData);
        serializeKeyPtrs(nodeData, keyPtrData);
        sprintf(outputBuf+strlen(outputBuf), "%s", keyPtrData);
        releaseBuffer(&keyPtrData);
    }
    
    return RC_OK;
}

RC writeBufferData(BM_BufferPool* memPool, BM_PageHandle* pageHandle, char* content, int pageId) {
    pinPage(memPool, pageHandle, pageId);
    
    memset(pageHandle->data, '\0', 100);
    sprintf(pageHandle->data, "%s", content);
    
    markDirty(memPool, pageHandle);
    unpinPage(memPool, pageHandle);
    
    return RC_OK;
}

RC propagateSplit(BTreeHandle *treeHandle, int pageId, data keyInfo) {
    BM_BufferPool *memPool = ((tree_DS*)treeHandle->mgmtData)->memoryPool;
    BM_PageHandle *pageHandle = ((tree_DS*)treeHandle->mgmtData)->pageAccessor;
    SM_FileHandle diskFile = ((tree_DS*)treeHandle->mgmtData)->diskFile;
    
    int maxKeys = ((tree_DS*)treeHandle->mgmtData)->fileMetaInfo.nodeCapacity;
    int nodeCount = ((tree_DS*)treeHandle->mgmtData)->fileMetaInfo.totalNodeCount;
    
    if(pageId != -1) {
        page_struct_data targetNode;
        loadNodeData(memPool, pageHandle, &targetNode, pageId);
        insertRouteKey(&targetNode, keyInfo);
        
        if(targetNode.numEntries > maxKeys) {
            float *leftNodePtrs = (float *)malloc(10*sizeof(float));
            int itemCount = 0, *leftNodeKeys = (int *)malloc(10*sizeof(int));
            size_t idx = 0;
            while(idx < (int)ceil((targetNode.numEntries)/2)) {
                leftNodeKeys[itemCount] = targetNode.nodeKeys[idx];
                leftNodePtrs[itemCount] = targetNode.childPtrs[idx];
                itemCount++;
                idx++;
            }
            leftNodePtrs[itemCount] = targetNode.childPtrs[itemCount];
            itemCount++;

            int rightItemCount = 0, *rightNodeKeys = (int *)malloc(10*sizeof(int));
            float *rightNodePtrs = (float *)malloc(10*sizeof(float));
            idx = itemCount;
            while(idx < targetNode.numEntries + 2) {
                rightNodeKeys[rightItemCount] = targetNode.nodeKeys[idx];
                rightNodePtrs[rightItemCount] = targetNode.childPtrs[idx];
                rightItemCount++;
                idx++;
            }
            rightNodePtrs[rightItemCount] = targetNode.childPtrs[itemCount];

            ensureCapacity(nodeCount + 2, &diskFile);
            nodeCount += 1;
            ((tree_DS*)treeHandle->mgmtData)->fileMetaInfo.totalNodeCount++;

            page_struct_data rightNode;
            rightNode.isLeaf = 0;
            rightNode.currentPageNum = nodeCount;
            rightNode.numEntries = (int)floor((maxKeys+1)/2);
            rightNode.nodeKeys = rightNodeKeys;
            rightNode.childPtrs = rightNodePtrs;
            rightNode.parentPageNum = targetNode.parentPageNum;

            char *serializedData;
            allocateBuffer(&serializedData);
            serializeNodeData(&rightNode, serializedData);
            writeBufferData(memPool, pageHandle, serializedData, rightNode.currentPageNum);
            releaseBuffer(&serializedData);

            page_struct_data leftNode;
            leftNode.isLeaf = 0;
            leftNode.currentPageNum = targetNode.currentPageNum;
            leftNode.numEntries = (int)floor((maxKeys+1)/2);
            leftNode.nodeKeys = leftNodeKeys;
            leftNode.childPtrs = leftNodePtrs;
            leftNode.parentPageNum = targetNode.parentPageNum;

            allocateBuffer(&serializedData);
            serializeNodeData(&leftNode, serializedData);
            writeBufferData(memPool, pageHandle, serializedData, leftNode.currentPageNum);
            releaseBuffer(&serializedData);

            int parentPage = targetNode.parentPageNum;
            float leftPtr = leftNode.currentPageNum;
            float rightPtr = rightNode.currentPageNum;

            data splitInfo;
            splitInfo.keyValue = targetNode.nodeKeys[(int)ceil((maxKeys+1)/2)];
            splitInfo.leftChildPtr = leftPtr;
            splitInfo.rightChildPtr = rightPtr;

            updateParentLinks(treeHandle, rightNode);
            propagateSplit(treeHandle, parentPage, splitInfo);
        } else {
            char *serializedData;
            allocateBuffer(&serializedData);
            serializeNodeData(&targetNode, serializedData);
            writeBufferData(memPool, pageHandle, serializedData, targetNode.currentPageNum);
            releaseBuffer(&serializedData);
            return RC_OK;
        }
    } else {
        int nodeCount = ((tree_DS*)treeHandle->mgmtData)->fileMetaInfo.totalNodeCount;
        ensureCapacity(nodeCount+2, &diskFile);

        page_struct_data newRoot;
        newRoot.currentPageNum = nodeCount+1;

        int *rootKeys = (int *)malloc(10*sizeof(int));
        rootKeys[0] = keyInfo.keyValue;

        float *rootPtrs = (float *)malloc(10*sizeof(float));
        rootPtrs[0] = keyInfo.leftChildPtr;
        rootPtrs[1] = keyInfo.rightChildPtr;

        newRoot.nodeKeys = rootKeys;
        newRoot.childPtrs = rootPtrs;
        newRoot.numEntries = 1;
        newRoot.parentPageNum = -1;
        newRoot.isLeaf = 0;

        ((tree_DS*)treeHandle->mgmtData)->fileMetaInfo.totalNodeCount++;
        ((tree_DS*)treeHandle->mgmtData)->fileMetaInfo.rootNodePage = newRoot.currentPageNum;

        char *serializedData;
        allocateBuffer(&serializedData);
        serializeNodeData(&newRoot, serializedData);
        writeBufferData(memPool, pageHandle, serializedData, newRoot.currentPageNum);
        releaseBuffer(&serializedData);

        updateParentLinks(treeHandle, newRoot);
    }
    
    return RC_OK;
}

RC updateParentLinks(BTreeHandle* tree, page_struct_data node) {
    BM_BufferPool *memPool = ((tree_DS*)tree->mgmtData)->memoryPool;
    BM_PageHandle *pageHandle = ((tree_DS*)tree->mgmtData)->pageAccessor;
    
    size_t childIdx = 0;
    
    while(childIdx < node.numEntries+1) {
        page_struct_data childNode;
        loadNodeData(memPool, pageHandle, &childNode, node.childPtrs[childIdx]);
        
        childNode.parentPageNum = node.currentPageNum;
        
        char *serializedData;
        allocateBuffer(&serializedData);
        serializeNodeData(&childNode, serializedData);
        writeBufferData(memPool, pageHandle, serializedData, childNode.currentPageNum);
        releaseBuffer(&serializedData);
        childIdx++;
    }
    
    return RC_OK;
}

RC insertRouteKey(page_struct_data* nodeData, data keyInfo) {
    int *updatedKeys = (int*)malloc(sizeof(int)*10);
    float *updatedPtrs = (float*)malloc(sizeof(int)*10);
    int insertPos = 0;
    
    while(keyInfo.keyValue > nodeData->nodeKeys[insertPos] && insertPos < nodeData->numEntries) {
        updatedKeys[insertPos] = nodeData->nodeKeys[insertPos];
        updatedPtrs[insertPos] = nodeData->childPtrs[insertPos];
        insertPos++;
    }

    if(keyInfo.keyValue == nodeData->nodeKeys[insertPos] && insertPos < nodeData->numEntries) {
        return RC_IM_KEY_ALREADY_EXISTS;
    }
    else {
        updatedKeys[insertPos] = keyInfo.keyValue;
        updatedPtrs[insertPos] = keyInfo.leftChildPtr;
        updatedPtrs[insertPos+1] = keyInfo.rightChildPtr;
        insertPos++;
        updatedKeys[insertPos] = nodeData->nodeKeys[insertPos-1];
        insertPos++;
    }

    while(insertPos < nodeData->numEntries+2) {
        updatedKeys[insertPos] = nodeData->nodeKeys[insertPos-1];
        updatedPtrs[insertPos] = nodeData->childPtrs[insertPos-1];
        insertPos++;
    }

    updatedPtrs[insertPos] = -1;
    free(nodeData->nodeKeys);
    free(nodeData->childPtrs);
    nodeData->numEntries++;
    nodeData->childPtrs = updatedPtrs;
    nodeData->nodeKeys = updatedKeys;
   
    return RC_OK;
}

RC removeKeyFromLeaf(page_struct_data* nodeData, int targetKey) {
    int tempKeys[5] = {0};
    float tempPtrs[5] = {0};
    bool keyFound = false;
    int validCount = 0;
    
    for(int i = 0; i < nodeData->numEntries; i++) {
        if(targetKey == nodeData->nodeKeys[i] && i < nodeData->numEntries) {
            keyFound = true;
            continue;
        }
        tempKeys[validCount] = nodeData->nodeKeys[i];
        tempPtrs[validCount] = nodeData->childPtrs[i];
        validCount++;
    }
    
    if(!keyFound) {
        return RC_IM_KEY_NOT_FOUND;
    }
    
    nodeData->numEntries -= 1;
    tempPtrs[validCount] = -1;
    
    size_t updateIdx = 0;
    while(updateIdx < validCount) {
        nodeData->nodeKeys[updateIdx] = tempKeys[updateIdx];
        nodeData->childPtrs[updateIdx] = tempPtrs[updateIdx];
        updateIdx++;
    }
    
    nodeData->childPtrs[validCount] = tempPtrs[validCount];
    
    return RC_OK;
}

RC collectLeafNodes(page_struct_data startNode, BM_BufferPool* memPool, BM_PageHandle* pageHandle, int* leafList) {   
    if(!startNode.isLeaf) {
        size_t childIdx = 0;
        while(childIdx < startNode.numEntries+1) {
            page_struct_data childNode;
            loadNodeData(memPool, pageHandle, &childNode, (int)startNode.childPtrs[childIdx]);
            if(collectLeafNodes(childNode, memPool, pageHandle, leafList) == RC_OK) {
                childIdx++;
                continue;
            }
            childIdx++;
        }
    }
    else {
        leafList[leafCounter] = startNode.currentPageNum;
        leafCounter += 1;
        return RC_OK;
    }
    return RC_OK;
}

//****************************************************************************************


//********************************Index Access functions***********************************

// to find the given key
RC findKey(BTreeHandle *tree, Value *key, RID *result) {
    // Get the buffer manager resources from the tree
    SM_FileHandle diskFile = ((tree_DS*)tree->mgmtData)->diskFile;
    BM_PageHandle *pageHandle = ((tree_DS*)tree->mgmtData)->pageAccessor;
    BM_BufferPool *memPool = ((tree_DS*)tree->mgmtData)->memoryPool;
    
    // Load the root page
    page_struct_data rootNode;
    int rootPageId = ((tree_DS*)tree->mgmtData)->fileMetaInfo.rootNodePage;
    loadNodeData(memPool, pageHandle, &rootNode, rootPageId);
    
    // Find the leaf page containing the key
    page_struct_data leafNode = findTargetLeaf(memPool, pageHandle, rootNode, key->v.intV);
    
    // Search for the key in the leaf page
    size_t keyIdx = 0;
    while(keyIdx < leafNode.numEntries) {
        if(leafNode.nodeKeys[keyIdx] == key->v.intV) {
            // Found the key, extract page and slot from the pointer
            float ptrValue = leafNode.childPtrs[keyIdx];
            int scaledValue = round(ptrValue * 10);
            result->page = scaledValue / 10;
            result->slot = scaledValue % 10;
            
            return RC_OK;
        }
        keyIdx++;
    }
    
    // Key not found in the leaf page
    return RC_IM_KEY_NOT_FOUND;
}

RC insertKey(BTreeHandle *tree, Value *key, RID rid) {
    // Get resources from the tree management structure
    BM_PageHandle *pageHandle = ((tree_DS*)tree->mgmtData)->pageAccessor;
    BM_BufferPool *memPool = ((tree_DS*)tree->mgmtData)->memoryPool;
    SM_FileHandle diskFile = ((tree_DS*)tree->mgmtData)->diskFile;

    // Get B-tree configuration
    int maxKeys = ((tree_DS*)tree->mgmtData)->fileMetaInfo.nodeCapacity;
    int nodeCount = ((tree_DS*)tree->mgmtData)->fileMetaInfo.totalNodeCount;
    int rootPageId = ((tree_DS*)tree->mgmtData)->fileMetaInfo.rootNodePage;
    
    // Load the root page
    page_struct_data rootNode;
    loadNodeData(memPool, pageHandle, &rootNode, rootPageId);

    // Find the leaf page for insertion
    page_struct_data targetLeaf = findTargetLeaf(memPool, pageHandle, rootNode, key->v.intV);
    
    // Try to insert the key into the leaf page
    if(insertKeyToLeaf(&targetLeaf, key->v.intV, rid) == RC_IM_KEY_ALREADY_EXISTS) {
        return RC_IM_KEY_ALREADY_EXISTS;
    }
    
    // Handle page split if necessary
    if(targetLeaf.numEntries > maxKeys) {
        // Create new nodes and distribute entries
        int itemCount = 0;
        float *rightNodePtrs = (float*)malloc(10*sizeof(float));
        int *rightNodeKeys = (int*)malloc(10*sizeof(int));
        
        for(size_t i = (int)ceil((targetLeaf.numEntries)/2)+1; i < targetLeaf.numEntries; i++) {
            rightNodePtrs[itemCount] = targetLeaf.childPtrs[i];
            rightNodeKeys[itemCount] = targetLeaf.nodeKeys[i];
            itemCount++;
        }
        rightNodePtrs[itemCount] = -1;
        
        itemCount = 0;
        int *leftNodeKeys = (int*)malloc(10*sizeof(int));
        float *leftNodePtrs = (float*)malloc(10*sizeof(float));

        for(size_t i = 0; i <= (int)ceil((targetLeaf.numEntries)/2); i++) {
            leftNodeKeys[itemCount] = targetLeaf.nodeKeys[i];
            leftNodePtrs[itemCount] = targetLeaf.childPtrs[i];
            itemCount++;
        }
        leftNodePtrs[itemCount] = -1;

        ensureCapacity(nodeCount + 2, &diskFile);
        nodeCount += 1;
        ((tree_DS*)tree->mgmtData)->fileMetaInfo.totalNodeCount++;

        // Create right leaf node
        page_struct_data rightNode;
        rightNode.currentPageNum = nodeCount;
        rightNode.isLeaf = 1;
        rightNode.childPtrs = rightNodePtrs;
        rightNode.numEntries = (int)floor((maxKeys+1)/2);
        rightNode.nodeKeys = rightNodeKeys;
        rightNode.parentPageNum = (targetLeaf.parentPageNum == -1) ? 3 : targetLeaf.parentPageNum;
        
        // Write right node to buffer
        char *serialBuffer;
        allocateBuffer(&serialBuffer);
        serializeNodeData(&rightNode, serialBuffer);
        writeBufferData(memPool, pageHandle, serialBuffer, rightNode.currentPageNum);
        releaseBuffer(&serialBuffer);

        // Update left leaf node
        page_struct_data leftNode;
        leftNode.isLeaf = 1;
        leftNode.currentPageNum = targetLeaf.currentPageNum;
        leftNode.numEntries = (int)ceil((maxKeys+1)/2)+1;
        leftNode.nodeKeys = leftNodeKeys;
        leftNode.childPtrs = leftNodePtrs;
        leftNode.parentPageNum = (targetLeaf.parentPageNum == -1) ? 3 : targetLeaf.parentPageNum;
        
        // Write left node to buffer
        allocateBuffer(&serialBuffer);
        serializeNodeData(&leftNode, serialBuffer);
        writeBufferData(memPool, pageHandle, serialBuffer, leftNode.currentPageNum);
        releaseBuffer(&serialBuffer);

        // Prepare data for propagation
        int parentPage = targetLeaf.parentPageNum;
        float leftPtr = leftNode.currentPageNum, rightPtr = rightNode.currentPageNum;

        data splitInfo;
        splitInfo.leftChildPtr = leftPtr;
        splitInfo.keyValue = rightNode.nodeKeys[0];
        splitInfo.rightChildPtr = rightPtr;

        // Propagate split upward
        propagateSplit(tree, parentPage, splitInfo);
    } else {
        // No split needed, just update the page
        char *serialBuffer;
        allocateBuffer(&serialBuffer);
        serializeNodeData(&targetLeaf, serialBuffer);
        writeBufferData(memPool, pageHandle, serialBuffer, targetLeaf.currentPageNum);
        releaseBuffer(&serialBuffer);
    }

    // Update entry count and flush changes
    ((tree_DS*)tree->mgmtData)->fileMetaInfo.totalKeyCount++;
    forceFlushPool(memPool);
    
    return RC_OK;
}

RC deleteKey(BTreeHandle *tree, Value *key) {
    // Extract buffer management resources from tree handle
    tree_DS *mgmtInfo = (tree_DS*)tree->mgmtData;
    BM_BufferPool *memPool = mgmtInfo->memoryPool;
    BM_PageHandle *pageHandle = mgmtInfo->pageAccessor;
    
    // Locate the root node information
    int rootPageId = mgmtInfo->fileMetaInfo.rootNodePage;
    page_struct_data rootNode;
    
    // Load root node data into memory
    loadNodeData(memPool, pageHandle, &rootNode, rootPageId);
    
    // Navigate to appropriate leaf node containing the target key
    page_struct_data targetLeaf = findTargetLeaf(memPool, pageHandle, rootNode, key->v.intV);
    
    // Attempt to remove the key from the leaf node
    RC deleteStatus = removeKeyFromLeaf(&targetLeaf, key->v.intV);
    
    // Check if key was found and deleted
    if (deleteStatus == RC_IM_KEY_NOT_FOUND) {
        return RC_IM_KEY_NOT_FOUND;
    }
    
    // Prepare to persist changes to disk
    char *serializedData = NULL;
    
    // Allocate memory for serialized node data
    allocateBuffer(&serializedData);
    
    // Convert node structure to serialized format
    serializeNodeData(&targetLeaf, serializedData);
    
    // Write updated node back to storage
    writeBufferData(memPool, pageHandle, serializedData, targetLeaf.currentPageNum);
    
    // Release memory used for serialization
    releaseBuffer(&serializedData);
    
    // Return success
    return RC_OK;
}

RC openTreeScan(BTreeHandle *tree, BT_ScanHandle **handle) {
    // Retrieve necessary components for scanning
    tree_DS *mgmtInfo = (tree_DS*)tree->mgmtData;
    BM_PageHandle *pageHandle = mgmtInfo->pageAccessor;
    BM_BufferPool *memPool = mgmtInfo->memoryPool;
    
    // Set up scan management structures
    scan_tree_data *scanState = (scan_tree_data*)malloc(sizeof(scan_tree_data));
    BT_ScanHandle *scanController = (BT_ScanHandle*)malloc(sizeof(BT_ScanHandle));
    
    // Store in global variables
    scanContext = scanState;
    treeScanHandle = scanController;
    
    // Access the root node of the tree
    int rootPageId = mgmtInfo->fileMetaInfo.rootNodePage;
    page_struct_data rootNode;
    loadNodeData(memPool, pageHandle, &rootNode, rootPageId);
    
    // Find all leaf pages in the tree
    int *leafNodeArray = (int*)malloc(100 * sizeof(int));
    leafCounter = 0; // Reset global leaf counter
    
    // Traverse tree to identify all leaf nodes
    collectLeafNodes(rootNode, memPool, pageHandle, leafNodeArray);
    
    // Initialize scan state with first leaf page
    scanState->leafNodeList = leafNodeArray;
    scanState->activeNodePage = leafNodeArray[0];
    
    // Load data from first leaf page
    page_struct_data firstLeafData;
    loadNodeData(memPool, pageHandle, &firstLeafData, scanState->activeNodePage);
    
    // Configure scan state parameters
    scanState->currentNodeData = firstLeafData;
    scanState->nextLeafNodeIdx = 1;
    scanState->currentKeyPosition = 0;
    scanState->leafNodeCount = leafCounter;
    scanState->pageInMemory = 1;
    
    // Setup scan handle
    scanController->mgmtData = scanState;
    scanController->tree = tree;
    *handle = scanController;
    
    return RC_OK;
}

RC nextEntry(BT_ScanHandle *handle, RID *result) {
    // Extract required components for traversal
    tree_DS *treeInfo = (tree_DS*)handle->tree->mgmtData;
    BM_BufferPool *memPool = treeInfo->memoryPool;
    BM_PageHandle *pageHandle = treeInfo->pageAccessor;
    scan_tree_data *scanState = handle->mgmtData;
    
    // Check if we've reached the end of current page
    if (scanState->currentKeyPosition >= scanState->currentNodeData.numEntries) {
        // Verify if more pages exist to scan
        if (scanState->nextLeafNodeIdx == -1) {
            // No more entries available
            return RC_IM_NO_MORE_ENTRIES;
        }
        
        // Move to next leaf page
        int nextPageIdx = scanState->nextLeafNodeIdx;
        scanState->activeNodePage = scanState->leafNodeList[nextPageIdx];
        scanState->pageInMemory = 0;
        scanState->nextLeafNodeIdx++;
        
        // Update next page position or mark end of pages
        if (scanState->nextLeafNodeIdx >= scanState->leafNodeCount) {
            scanState->nextLeafNodeIdx = -1; // No more pages after this
        }
    }
    
    // Load page data if needed
    if (scanState->pageInMemory == 0) {
        page_struct_data pageData;
        loadNodeData(memPool, pageHandle, &pageData, scanState->activeNodePage);
        
        // Update traversal state
        scanState->currentNodeData = pageData;
        scanState->currentKeyPosition = 0;
        scanState->pageInMemory = 1;
    }
    
    // Extract record information from current position
    int currPos = scanState->currentKeyPosition;
    float ptrValue = scanState->currentNodeData.childPtrs[currPos];
    
    // Convert pointer value to RID components
    int scaledValue = round(ptrValue * 10);
    result->page = scaledValue / 10;
    result->slot = scaledValue % 10;
    
    // Move to next position for subsequent call
    scanState->currentKeyPosition++;
    
    return RC_OK;
}

RC closeTreeScan(BT_ScanHandle *handle) {
    // Clean up scan data structures
    if (handle) {
        // Free scan metadata if exists
        if (handle->mgmtData) {
            free(handle->mgmtData);
        }
        
        // Free scan handle
        free(handle);
    }
    
    // Clear handle reference
    handle = NULL;
    
    return RC_OK;
}